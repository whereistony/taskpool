// taskpool - a small, header-only C++17 thread pool.
//
//     taskpool::ThreadPool pool(4);                       // 4 worker threads
//     auto square = pool.submit([](int x) { return x * x; }, 7);
//     int result = square.get();                          // 49
//
// - submit() returns a std::future; an exception thrown by a task is
//   rethrown by future::get()
// - the queue is bounded: when it is full, submit() blocks (backpressure)
// - shutdown() and the destructor finish every queued task, then join
//   the worker threads
#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace taskpool {

class ThreadPool {
public:
    // threads:        number of worker threads (default: one per hardware thread)
    // queue_capacity: tasks that may wait in the queue before submit() blocks
    explicit ThreadPool(std::size_t threads = default_thread_count(),
                        std::size_t queue_capacity = 1024);

    // Finishes all queued tasks, then joins the workers.
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // Queue f(args...) and return a future for its result. Arguments are
    // copied or moved into the task; use std::ref to pass a reference.
    // Blocks while the queue is full. Throws std::runtime_error after shutdown().
    template <class F, class... Args>
    auto submit(F&& f, Args&&... args)
        -> std::future<std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>>;

    // Blocks until the queue is empty and no task is running.
    // Do not call it from inside a task: it would wait for itself.
    void wait_idle();

    // Stops accepting tasks, finishes the queued ones and joins the workers.
    // Safe to call more than once. Do not call it from inside a task.
    void shutdown();

    std::size_t thread_count() const noexcept { return workers_.size(); }
    std::size_t queue_capacity() const noexcept { return capacity_; }

    static std::size_t default_thread_count() noexcept
    {
        unsigned n = std::thread::hardware_concurrency();
        return n == 0 ? 1 : n;
    }

private:
    void worker_loop();

    std::mutex mutex_;
    std::condition_variable has_work_;   // workers wait here for tasks
    std::condition_variable has_space_;  // submit() waits here while the queue is full
    std::condition_variable idle_;       // wait_idle() waits here
    std::deque<std::function<void()>> queue_;
    std::size_t capacity_;
    std::size_t running_ = 0;            // tasks being executed right now
    bool stopping_ = false;

    std::once_flag shutdown_once_;
    std::vector<std::thread> workers_;
};

// ------------------------------------------------------------------------

inline ThreadPool::ThreadPool(std::size_t threads, std::size_t queue_capacity)
    : capacity_(queue_capacity)
{
    if (threads == 0)
        throw std::invalid_argument("taskpool: need at least one thread");
    if (queue_capacity == 0)
        throw std::invalid_argument("taskpool: queue_capacity must be at least 1");

    workers_.reserve(threads);
    try {
        for (std::size_t i = 0; i < threads; ++i)
            workers_.emplace_back([this] { worker_loop(); });
    } catch (...) {
        shutdown();  // join the threads that did start, then report the error
        throw;
    }
}

inline ThreadPool::~ThreadPool()
{
    shutdown();
}

template <class F, class... Args>
auto ThreadPool::submit(F&& f, Args&&... args)
    -> std::future<std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>>
{
    using R = std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>;

    // packaged_task stores the result, or the exception, for the future.
    // It can only be moved, while std::function must be copyable, so the
    // queue holds a shared_ptr to it.
    auto task = std::make_shared<std::packaged_task<R()>>(
        [fn = std::forward<F>(f),
         stored = std::tuple<std::decay_t<Args>...>(std::forward<Args>(args)...)]() mutable -> R {
            return std::apply(std::move(fn), std::move(stored));
        });
    std::future<R> result = task->get_future();

    {
        std::unique_lock<std::mutex> lock(mutex_);
        has_space_.wait(lock, [this] { return stopping_ || queue_.size() < capacity_; });
        if (stopping_)
            throw std::runtime_error("taskpool: submit() after shutdown()");
        queue_.emplace_back([task] { (*task)(); });
    }
    has_work_.notify_one();
    return result;
}

inline void ThreadPool::worker_loop()
{
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        has_work_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
        if (queue_.empty())
            return;  // shutting down and nothing left to do

        std::function<void()> job = std::move(queue_.front());
        queue_.pop_front();
        ++running_;
        lock.unlock();
        has_space_.notify_one();

        job();          // never throws: packaged_task puts exceptions into the future
        job = nullptr;  // destroy the task and what it captured before it counts
                        // as done, so nothing of it outlives wait_idle()/shutdown()
        lock.lock();
        --running_;
        if (running_ == 0 && queue_.empty())
            idle_.notify_all();
    }
}

inline void ThreadPool::wait_idle()
{
    std::unique_lock<std::mutex> lock(mutex_);
    idle_.wait(lock, [this] { return queue_.empty() && running_ == 0; });
}

inline void ThreadPool::shutdown()
{
    std::call_once(shutdown_once_, [this] {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        has_work_.notify_all();   // idle workers: drain the queue, then exit
        has_space_.notify_all();  // blocked submit() calls: throw instead of waiting
        for (std::thread& t : workers_)
            if (t.joinable())
                t.join();
    });
}

}  // namespace taskpool
