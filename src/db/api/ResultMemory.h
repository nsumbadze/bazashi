// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>

namespace bazashi::db {

/// Limits retained result data, including chunks queued for delivery. This is
/// not a process RSS limit: libpq's current result and allocator overhead are
/// outside the chunk storage that bazashi owns.
class ResultMemoryBudget {
public:
    static constexpr std::size_t kDefaultBytes = std::size_t{256} * 1024U * 1024U;
    explicit ResultMemoryBudget(std::size_t limit = kDefaultBytes)
        : m_limit(limit) {}

    [[nodiscard]] std::size_t usedBytes() const noexcept {
        return m_used.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::size_t limitBytes() const noexcept { return m_limit; }

private:
    friend class ResultMemoryReservation;
    [[nodiscard]] bool acquire(std::size_t bytes) noexcept;
    void release(std::size_t bytes) noexcept;

    const std::size_t m_limit;
    std::atomic<std::size_t> m_used{0};
};

/// Travels with a chunk until its final consumer releases it. Reserving before
/// allocation means a blocked GUI cannot accumulate an unaccounted event queue.
class ResultMemoryReservation {
public:
    ResultMemoryReservation() = default;
    ~ResultMemoryReservation();
    ResultMemoryReservation(ResultMemoryReservation&& other) noexcept;
    ResultMemoryReservation& operator=(ResultMemoryReservation&& other) noexcept;
    ResultMemoryReservation(const ResultMemoryReservation&) = delete;
    ResultMemoryReservation& operator=(const ResultMemoryReservation&) = delete;

    [[nodiscard]] static std::optional<ResultMemoryReservation>
    acquire(std::shared_ptr<ResultMemoryBudget> budget, std::size_t bytes);

private:
    ResultMemoryReservation(std::shared_ptr<ResultMemoryBudget> budget, std::size_t bytes);
    void reset() noexcept;
    std::shared_ptr<ResultMemoryBudget> m_budget;
    std::size_t m_bytes = 0;
};

struct ResultLimits {
    /// Zero removes the cumulative limit for a consumer that releases chunks
    /// as it writes them. The shared live-memory budget always remains active.
    std::size_t maxBytes = std::size_t{128} * 1024U * 1024U;
    std::size_t maxRows = 1000000U;

    [[nodiscard]] static ResultLimits streaming() { return {.maxBytes = 0, .maxRows = 0}; }
};

} // namespace bazashi::db
