// primes - count the primes below a limit with 1, 2, 4 ... threads and
// print the speedup. A CPU-bound job split into many small tasks.
//
//     ./primes [limit] [max_threads]
#include "taskpool/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <vector>

namespace {

bool is_prime(unsigned long n)
{
    if (n < 2)
        return false;
    if (n % 2 == 0)
        return n == 2;
    for (unsigned long d = 3; d * d <= n; d += 2)
        if (n % d == 0)
            return false;
    return true;
}

// Primes in [from, to)
unsigned long count_primes(unsigned long from, unsigned long to)
{
    unsigned long count = 0;
    for (unsigned long n = from; n < to; ++n)
        if (is_prime(n))
            ++count;
    return count;
}

}  // namespace

int main(int argc, char** argv)
{
    const unsigned long limit = argc > 1 ? std::strtoul(argv[1], nullptr, 10) : 5000000UL;
    const std::size_t max_threads =
        argc > 2 ? std::strtoul(argv[2], nullptr, 10) : taskpool::ThreadPool::default_thread_count();
    const unsigned long chunks = 256;
    const unsigned long step = std::max(1UL, (limit + chunks - 1) / chunks);

    std::printf("Counting primes below %lu in chunks of %lu numbers\n\n", limit, step);
    std::printf("%-9s %-8s %-9s %s\n", "threads", "time", "speedup", "primes");

    double baseline = 0.0;
    for (std::size_t threads = 1; threads <= max_threads; threads *= 2) {
        const auto start = std::chrono::steady_clock::now();

        taskpool::ThreadPool pool(threads);
        std::vector<std::future<unsigned long>> parts;
        for (unsigned long from = 0; from < limit; from += step)
            parts.push_back(pool.submit(count_primes, from, std::min(from + step, limit)));

        unsigned long total = 0;
        for (auto& part : parts)
            total += part.get();

        const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
        if (threads == 1)
            baseline = took.count();
        char time[16], speedup[16];
        std::snprintf(time, sizeof time, "%.2f s", took.count());
        std::snprintf(speedup, sizeof speedup, "%.2fx", baseline / took.count());
        std::printf("%-9zu %-8s %-9s %lu\n", threads, time, speedup, total);
    }
    return 0;
}
