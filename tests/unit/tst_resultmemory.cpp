// SPDX-License-Identifier: GPL-3.0-or-later
#include <QRegularExpression>
#include <QTest>

#include <atomic>
#include <limits>
#include <thread>
#include <vector>

#include "db/api/ResultChunk.h"
#include "db/api/ResultMemory.h"

using namespace bazashi::db;

class TestResultMemory : public QObject {
    Q_OBJECT
private slots:
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void reservationsCannotExceedCapacityOrOverflow();
    void movingAReservationTransfersItsRelease();
    void aChunkRemainsChargedUntilItsLastConsumerReleasesIt();
    void concurrentProducersShareOneLimit();
};

void TestResultMemory::reservationsCannotExceedCapacityOrOverflow() {
    auto budget = std::make_shared<ResultMemoryBudget>(100);
    auto first = ResultMemoryReservation::acquire(budget, 60);
    QVERIFY(first.has_value());
    QVERIFY(!ResultMemoryReservation::acquire(budget, 41));
    QVERIFY(!ResultMemoryReservation::acquire(budget, std::numeric_limits<std::size_t>::max()));
    auto second = ResultMemoryReservation::acquire(budget, 40);
    QVERIFY(second.has_value());
    QCOMPARE(budget->usedBytes(), std::size_t{100});
    first.reset();
    QCOMPARE(budget->usedBytes(), std::size_t{40});
    QVERIFY(ResultMemoryReservation::acquire(budget, 60).has_value());
    second.reset();
    QCOMPARE(budget->usedBytes(), std::size_t{0});
}

void TestResultMemory::movingAReservationTransfersItsRelease() {
    auto budget = std::make_shared<ResultMemoryBudget>(100);
    auto first = ResultMemoryReservation::acquire(budget, 60);
    auto second = ResultMemoryReservation::acquire(budget, 40);
    QVERIFY(first && second);
    *second = std::move(*first);
    QCOMPARE(budget->usedBytes(), std::size_t{60});
    first.reset();
    QCOMPARE(budget->usedBytes(), std::size_t{60});
    second.reset();
    QCOMPARE(budget->usedBytes(), std::size_t{0});
}

void TestResultMemory::aChunkRemainsChargedUntilItsLastConsumerReleasesIt() {
    auto budget = std::make_shared<ResultMemoryBudget>(100);
    auto reservation = ResultMemoryReservation::acquire(budget, 80);
    QVERIFY(reservation);
    auto producer = std::make_shared<ResultChunk>(1, std::move(*reservation));
    producer->reserve(1, 4);
    producer->appendValue("data", 4, false);
    ResultChunkPtr queued = producer;
    ResultChunkPtr model = queued;
    producer.reset();
    queued.reset();
    QCOMPARE(budget->usedBytes(), std::size_t{80});
    QVERIFY(!ResultMemoryReservation::acquire(budget, 21));
    std::thread release([consumer = std::move(model)]() mutable { consumer.reset(); });
    release.join();
    QCOMPARE(budget->usedBytes(), std::size_t{0});
}

void TestResultMemory::concurrentProducersShareOneLimit() {
    auto budget = std::make_shared<ResultMemoryBudget>(256);
    std::atomic<bool> exceeded{false};
    std::atomic<int> admitted{0};
    std::vector<std::thread> producers;
    for (int index = 0; index < 8; ++index) {
        producers.emplace_back([&] {
            for (int attempt = 0; attempt < 1000; ++attempt) {
                auto reservation = ResultMemoryReservation::acquire(budget, 80);
                if (reservation) {
                    admitted.fetch_add(1);
                    if (budget->usedBytes() > budget->limitBytes()) {
                        exceeded.store(true);
                    }
                    std::this_thread::yield();
                }
            }
        });
    }
    for (auto& producer : producers) {
        producer.join();
    }
    QVERIFY(admitted.load() > 0);
    QVERIFY(!exceeded.load());
    QCOMPARE(budget->usedBytes(), std::size_t{0});
}

QTEST_GUILESS_MAIN(TestResultMemory)
#include "tst_resultmemory.moc"
