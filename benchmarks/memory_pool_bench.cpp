#include "universal_memory_pool/arena.hpp"
#include "universal_memory_pool/memory_pool.hpp"
#include "universal_memory_pool/pmr.hpp"

#include <chrono>
#include <future>
#include <iomanip>
#include <iostream>
#include <memory_resource>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using clock_type = std::chrono::steady_clock;

template <class Fn>
long long measure_us(Fn&& fn) {
    const auto start = clock_type::now();
    fn();
    const auto stop = clock_type::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(stop - start).count();
}

void print_result(std::string_view scenario, std::size_t operations, long long micros) {
    const double seconds = static_cast<double>(micros) / 1'000'000.0;
    const double ops_per_second = seconds > 0.0 ? static_cast<double>(operations) / seconds : 0.0;
    std::cout << scenario << ',' << operations << ',' << micros << ','
              << std::fixed << std::setprecision(2) << ops_per_second << '\n';
}

std::size_t pseudo_random_size(std::size_t index) noexcept {
    return 8 + ((index * 1103515245u + 12345u) % 512u);
}

void bench_fixed_object() {
    constexpr std::size_t kIterations = 20000;
    long long elapsed = measure_us([] {
        ump::object_pool<int> pool;
        pool.reserve(kIterations);
        std::vector<int*> values;
        values.reserve(kIterations);
        for (std::size_t index = 0; index < kIterations; ++index) {
            values.push_back(pool.create(static_cast<int>(index)));
        }
        for (int* value : values) {
            pool.destroy(value);
        }
    });
    print_result("fixed_object", kIterations * 2, elapsed);
}

void bench_random_small() {
    constexpr std::size_t kIterations = 20000;
    long long elapsed = measure_us([] {
        ump::memory_pool pool;
        std::vector<void*> values;
        values.reserve(kIterations);
        for (std::size_t index = 0; index < kIterations; ++index) {
            values.push_back(pool.allocate(pseudo_random_size(index)));
        }
        for (void* value : values) {
            pool.deallocate(value);
        }
    });
    print_result("random_small", kIterations * 2, elapsed);
}

void bench_arena() {
    constexpr std::size_t kIterations = 20000;
    long long elapsed = measure_us([] {
        ump::arena request_arena;
        for (std::size_t index = 0; index < kIterations; ++index) {
            (void)request_arena.make<int>(static_cast<int>(index));
        }
        request_arena.reset();
    });
    print_result("arena", kIterations, elapsed);
}

void bench_pmr_vector() {
    constexpr std::size_t kIterations = 20000;
    long long elapsed = measure_us([] {
        ump::memory_pool pool;
        ump::pool_memory_resource resource(pool);
        std::pmr::vector<int> values(&resource);
        values.reserve(kIterations);
        for (std::size_t index = 0; index < kIterations; ++index) {
            values.push_back(static_cast<int>(index));
        }
    });
    print_result("pmr_vector", kIterations, elapsed);
}

void bench_multithread() {
    constexpr std::size_t kThreads = 4;
    constexpr std::size_t kIterations = 5000;
    long long elapsed = measure_us([] {
        ump::memory_pool pool;
        std::vector<std::thread> workers;
        workers.reserve(kThreads);
        for (std::size_t thread = 0; thread < kThreads; ++thread) {
            workers.emplace_back([&pool] {
                for (std::size_t index = 0; index < kIterations; ++index) {
                    void* ptr = pool.allocate(48);
                    pool.deallocate(ptr);
                }
            });
        }
        for (auto& worker : workers) {
            worker.join();
        }
    });
    print_result("multithread", kThreads * kIterations * 2, elapsed);
}

void bench_remote_free() {
    constexpr std::size_t kIterations = 5000;
    long long elapsed = measure_us([] {
        ump::memory_pool pool;
        std::promise<std::vector<void*>> ready;
        std::future<std::vector<void*>> future = ready.get_future();

        std::thread owner([&] {
            std::vector<void*> values;
            values.reserve(kIterations);
            for (std::size_t index = 0; index < kIterations; ++index) {
                values.push_back(pool.allocate(48));
            }
            ready.set_value(std::move(values));
        });

        std::vector<void*> values = future.get();
        std::thread releaser([&] {
            for (void* value : values) {
                pool.deallocate(value);
            }
        });

        owner.join();
        releaser.join();
        pool.trim();
    });
    print_result("remote_free", kIterations * 2, elapsed);
}

} // namespace

int main() {
    std::cout << "scenario,operations,microseconds,ops_per_second\n";
    bench_fixed_object();
    bench_random_small();
    bench_arena();
    bench_pmr_vector();
    bench_multithread();
    bench_remote_free();
    return 0;
}
