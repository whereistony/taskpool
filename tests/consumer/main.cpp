#include <taskpool/thread_pool.hpp>

#include <cstdio>

int main()
{
    taskpool::ThreadPool pool(2);
    int answer = pool.submit([](int a, int b) { return a * b; }, 6, 7).get();
    std::printf("installed taskpool works: 6 * 7 = %d\n", answer);
    return answer == 42 ? 0 : 1;
}
