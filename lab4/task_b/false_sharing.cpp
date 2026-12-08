#include <iostream>
#include <thread>
#include <atomic>
#include <vector>
#include <chrono>

constexpr std::size_t CACHE_LINE_SIZE = 64;
const uint64_t NUM_ITERATIONS = 100000000;

struct AdjacentCounters {
    std::atomic<uint64_t> counters[2];
    AdjacentCounters() {
        counters[0].store(0);
        counters[1].store(0);
    }
};

struct alignas(CACHE_LINE_SIZE) PaddedCounter {
    std::atomic<uint64_t> value{0};
};

struct PaddedCounters {
    PaddedCounter c1;
    PaddedCounter c2;
};

void increment(std::atomic<uint64_t>& counter) {
    for (uint64_t i = 0; i < NUM_ITERATIONS; ++i) {
        counter.fetch_add(1, std::memory_order_relaxed);
    }
}

int main() {
    // Variant A: Adjacent
    {
        AdjacentCounters ac;
        auto start = std::chrono::high_resolution_clock::now();
        std::thread t1(increment, std::ref(ac.counters[0]));
        std::thread t2(increment, std::ref(ac.counters[1]));
        t1.join();
        t2.join();
        auto end = std::chrono::high_resolution_clock::now();
        std::chrono::duration<double> diff = end - start;
        std::cout << "Variant A (Adjacent) time: " << diff.count() << " s" << std::endl;
    }

    // Variant B: Padded
    {
        PaddedCounters pc;
        auto start = std::chrono::high_resolution_clock::now();
        std::thread t1(increment, std::ref(pc.c1.value));
        std::thread t2(increment, std::ref(pc.c2.value));
        t1.join();
        t2.join();
        auto end = std::chrono::high_resolution_clock::now();
        std::chrono::duration<double> diff = end - start;
        std::cout << "Variant B (Padded) time: " << diff.count() << " s" << std::endl;
    }

    return 0;
}
