# taskpool

A small, header-only C++17 thread pool: futures for results and exceptions,
a bounded queue with backpressure, and a clean shutdown. One header, only
the standard library, tested under ThreadSanitizer and AddressSanitizer.

![tests and benchmark](cover.png)

```cpp
#include <taskpool/thread_pool.hpp>

taskpool::ThreadPool pool(4);                              // 4 worker threads

auto sum = pool.submit([](int a, int b) { return a + b; }, 2, 3);
std::cout << sum.get() << '\n';                            // 5

auto bad = pool.submit([]() -> int { throw std::runtime_error("boom"); });
try {
    bad.get();
} catch (const std::exception& e) {
    std::cout << e.what() << '\n';                         // boom
}
```

The bundled benchmark counts primes in 256 chunks (2-core cloud VM, gcc 13, CMake Release build):

```
$ ./build/release/primes 5000000
Counting primes below 5000000 in chunks of 19532 numbers

threads   time     speedup   primes
1         1.05 s   1.00x     348513
2         0.53 s   1.99x     348513
```

## Features

- `submit(f, args...)` returns a `std::future` of the result; works with
  move-only arguments and results; use `std::ref` to pass a reference
- an exception thrown by a task is rethrown by `future::get()`; the worker thread keeps running
- bounded queue: when it is full, `submit()` waits for a free slot, so a fast
  producer cannot fill memory with pending work
- `wait_idle()` waits until the queue is empty and every task has finished
  and been destroyed; the pool can be reused afterwards
- `shutdown()` and the destructor stop accepting tasks, finish the queued ones
  and join all threads; a producer stuck on a full queue gets an exception
  instead of hanging
- CMake package: use it with `find_package`, `add_subdirectory` or `FetchContent`,
  or just copy the header

## Use it in your project

With FetchContent:

```cmake
include(FetchContent)
FetchContent_Declare(taskpool
    GIT_REPOSITORY https://github.com/whereistony/taskpool.git
    GIT_TAG main)
FetchContent_MakeAvailable(taskpool)

target_link_libraries(your_app PRIVATE taskpool::taskpool)
```

Or install it once and use `find_package`:

```sh
cmake --preset release
cmake --install build/release --prefix ~/.local
```

```cmake
find_package(taskpool 1.0 REQUIRED)
target_link_libraries(your_app PRIVATE taskpool::taskpool)
```

Tests are only built when taskpool is the main project, so pulling it into
another build adds nothing but the header.

## Build and test

Requires CMake 3.21+ and a C++17 compiler (gcc, clang).

```sh
cmake --preset release && cmake --build --preset release && ctest --preset release
cmake --preset tsan    && cmake --build --preset tsan    && ctest --preset tsan   # ThreadSanitizer
cmake --preset asan    && cmake --build --preset asan    && ctest --preset asan   # AddressSanitizer + UBSan
./build/release/primes 5000000                                                    # benchmark
```

The tests check results and argument passing, exceptions, `wait_idle()` and
reuse, that no task outlives `wait_idle()`, two tasks that can only finish if
they really run at the same time, backpressure on a full queue, shutdown
finishing the queue, `submit()` after shutdown, a blocked producer released by
shutdown, and 4 producer threads submitting 20,000 tasks at once.

They pass under ThreadSanitizer and AddressSanitizer with gcc 13 and clang 18
(300 repeated TSan runs with each compiler, no reports) and build without
warnings with `-Wall -Wextra -Wpedantic -Wshadow -Wconversion`. CI also
installs the package and builds a separate project against it.

## How it works

- One mutex and three condition variables: workers sleep on `has_work_`,
  `submit()` waits on `has_space_` while the queue is full, and `wait_idle()`
  waits on `idle_`.
- Each task is wrapped in a `std::packaged_task<R()>`, which stores the return
  value or the exception for the future. A `packaged_task` can only be moved
  while `std::function` must be copyable, so the queue holds a `shared_ptr` to it.
- Arguments are stored as decayed copies in a `std::tuple` and applied in the
  worker with `std::apply`, so a task never refers to the caller's temporaries.
- A worker destroys its task (and everything the lambda captured) before
  marking it as finished. Without that, a captured object could still be
  destroyed after `wait_idle()` returned, when the things it refers to may be gone.
- `shutdown()` runs once through `std::call_once`, so calling it from several
  places, or again from the destructor, is safe.

## Limitations

- One shared queue and no work stealing: fine for tasks of a millisecond or
  more, a bottleneck for millions of tiny tasks.
- No task priorities and no cancellation of queued tasks.
- Do not call `wait_idle()` or `shutdown()` from inside a task (it would wait
  for itself), and do not make a task wait for another task in a one-thread pool.
- With libstdc++, ThreadSanitizer can report a false data race when an
  exception travels between threads through a future, because libstdc++ itself
  is not instrumented. `tests/test_thread_pool.cpp` shows how the test avoids it.
