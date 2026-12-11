// Tests for taskpool::ThreadPool. Run with ctest, or under ThreadSanitizer
// with the tsan preset (see README).
#include "taskpool/thread_pool.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int checks = 0;
int failures = 0;

#define CHECK(cond)                                                           \
    do {                                                                      \
        ++checks;                                                             \
        if (!(cond)) {                                                        \
            ++failures;                                                       \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,       \
                         __LINE__, #cond);                                    \
        }                                                                     \
    } while (0)

using taskpool::ThreadPool;
using namespace std::chrono_literals;

int add(int a, int b) { return a + b; }

void test_results()
{
    ThreadPool pool(4);
    std::vector<std::future<int>> futures;
    for (int i = 0; i < 100; ++i)
        futures.push_back(pool.submit([](int x) { return x * x; }, i));

    long sum = 0;
    for (auto& f : futures)
        sum += f.get();
    CHECK(sum == 328350);  // 0^2 + 1^2 + ... + 99^2
}

void test_arguments()
{
    ThreadPool pool(2);

    CHECK(pool.submit(add, 2, 3).get() == 5);

    // move-only argument and result
    auto f = pool.submit([](std::unique_ptr<int> p) { return std::make_unique<int>(*p + 1); },
                         std::make_unique<int>(41));
    CHECK(*f.get() == 42);

    // a reference has to be passed explicitly
    int value = 0;
    pool.submit([](int& v) { v = 7; }, std::ref(value)).get();
    CHECK(value == 7);
}

void test_exceptions()
{
    ThreadPool pool(2);
    auto f = pool.submit([]() -> int { throw std::runtime_error("boom"); });

    std::exception_ptr error;
    try {
        f.get();
    } catch (...) {
        error = std::current_exception();
    }
    // Read the exception only after the worker has destroyed its task.
    // libstdc++ is not built with ThreadSanitizer, so TSan cannot see the
    // atomic reference count that keeps an exception alive across threads
    // and would report a false data race if the worker freed it.
    pool.wait_idle();

    bool caught = false;
    try {
        std::rethrow_exception(error);
    } catch (const std::runtime_error& e) {
        caught = std::string(e.what()) == "boom";
    }
    CHECK(caught);
    CHECK(pool.submit([] { return 42; }).get() == 42);  // the worker survived
}

// After wait_idle() returns, every task has been destroyed, including what
// its lambda captured.
void test_tasks_destroyed_before_idle()
{
    struct Probe {  // counts its living copies
        std::atomic<int>* alive;
        explicit Probe(std::atomic<int>* a) : alive(a) { alive->fetch_add(1); }
        Probe(const Probe& other) : alive(other.alive) { alive->fetch_add(1); }
        Probe& operator=(const Probe&) = delete;
        ~Probe() { alive->fetch_sub(1); }
    };

    ThreadPool pool(2);
    std::atomic<int> alive{0};
    {
        Probe probe(&alive);
        for (int i = 0; i < 50; ++i)
            pool.submit([probe] { std::this_thread::sleep_for(50us); });
    }
    pool.wait_idle();
    CHECK(alive.load() == 0);  // no copy is left inside the pool
}

void test_wait_idle()
{
    ThreadPool pool(3);
    pool.wait_idle();  // nothing queued: returns at once

    std::atomic<int> counter{0};
    for (int i = 0; i < 1000; ++i)
        pool.submit([&counter] { counter.fetch_add(1, std::memory_order_relaxed); });
    pool.wait_idle();
    CHECK(counter.load() == 1000);

    for (int i = 0; i < 10; ++i)  // the pool is reusable afterwards
        pool.submit([&counter] { counter.fetch_add(1, std::memory_order_relaxed); });
    pool.wait_idle();
    CHECK(counter.load() == 1010);
}

// Two tasks that wait for each other can only finish if they really run
// at the same time on different threads.
void test_runs_in_parallel()
{
    ThreadPool pool(2);
    std::promise<void> a_started, b_started;
    std::shared_future<void> a = a_started.get_future().share();
    std::shared_future<void> b = b_started.get_future().share();

    auto ta = pool.submit([&a_started, b] {
        a_started.set_value();
        return b.wait_for(5s) == std::future_status::ready;
    });
    auto tb = pool.submit([&b_started, a] {
        b_started.set_value();
        return a.wait_for(5s) == std::future_status::ready;
    });
    CHECK(ta.get());
    CHECK(tb.get());
}

// One worker, two queue slots: the fourth task must wait in submit().
void test_backpressure()
{
    ThreadPool pool(1, 2);
    std::promise<void> gate, started;
    std::shared_future<void> open = gate.get_future().share();

    pool.submit([open, &started] {
        started.set_value();
        open.wait();
    });
    started.get_future().wait();  // the worker is busy with task 1
    pool.submit([] {});           // queue: 1 of 2
    pool.submit([] {});           // queue: 2 of 2

    std::atomic<bool> submitted{false};
    std::thread producer([&] {
        pool.submit([] {});
        submitted = true;
    });
    std::this_thread::sleep_for(100ms);
    CHECK(!submitted);            // still blocked: the queue is full

    gate.set_value();             // let the worker go on
    producer.join();
    CHECK(submitted);
    pool.wait_idle();
}

void test_shutdown_finishes_queue()
{
    std::atomic<int> done{0};
    {
        ThreadPool pool(2, 500);
        for (int i = 0; i < 200; ++i)
            pool.submit([&done] {
                std::this_thread::sleep_for(100us);
                done.fetch_add(1, std::memory_order_relaxed);
            });
    }  // the destructor runs everything that was queued, then joins
    CHECK(done.load() == 200);
}

void test_submit_after_shutdown()
{
    ThreadPool pool(2);
    pool.shutdown();
    pool.shutdown();  // a second call does nothing

    bool threw = false;
    try {
        pool.submit([] {});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

// A producer blocked on a full queue gets an exception from shutdown()
// instead of hanging forever.
void test_shutdown_releases_blocked_submit()
{
    ThreadPool pool(1, 1);
    std::promise<void> gate, started;
    std::shared_future<void> open = gate.get_future().share();

    pool.submit([open, &started] {
        started.set_value();
        open.wait();
    });
    started.get_future().wait();
    pool.submit([] {});  // the queue is full now

    std::atomic<bool> threw{false};
    std::thread producer([&] {
        try {
            pool.submit([] {});
        } catch (const std::runtime_error&) {
            threw = true;
        }
    });
    std::this_thread::sleep_for(50ms);
    std::thread stopper([&] { pool.shutdown(); });  // waits for the running task
    std::this_thread::sleep_for(50ms);
    gate.set_value();
    producer.join();
    stopper.join();
    CHECK(threw);
}

void test_many_producers()
{
    ThreadPool pool(4, 64);
    std::atomic<long> sum{0};
    std::vector<std::thread> producers;
    for (int p = 0; p < 4; ++p)
        producers.emplace_back([&pool, &sum] {
            for (int i = 1; i <= 5000; ++i)
                pool.submit([&sum, i] { sum.fetch_add(i, std::memory_order_relaxed); });
        });
    for (auto& t : producers)
        t.join();
    pool.wait_idle();
    CHECK(sum.load() == 4L * 5000 * 5001 / 2);
}

void test_bad_arguments()
{
    bool threw_threads = false, threw_capacity = false;
    try {
        ThreadPool pool(0);
    } catch (const std::invalid_argument&) {
        threw_threads = true;
    }
    try {
        ThreadPool pool(1, 0);
    } catch (const std::invalid_argument&) {
        threw_capacity = true;
    }
    CHECK(threw_threads);
    CHECK(threw_capacity);
    CHECK(ThreadPool::default_thread_count() >= 1);
    CHECK(ThreadPool(3, 7).thread_count() == 3);
}

}  // namespace

int main()
{
    test_results();
    test_arguments();
    test_exceptions();
    test_tasks_destroyed_before_idle();
    test_wait_idle();
    test_runs_in_parallel();
    test_backpressure();
    test_shutdown_finishes_queue();
    test_submit_after_shutdown();
    test_shutdown_releases_blocked_submit();
    test_many_producers();
    test_bad_arguments();

    if (failures != 0) {
        std::printf("FAILED: %d of %d checks\n", failures, checks);
        return 1;
    }
    std::printf("all %d checks passed\n", checks);
    return 0;
}
