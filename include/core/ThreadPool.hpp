#pragma once
#include <vector>
#include <thread>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <future>
#include <stdexcept>

class ThreadPool {
public:
    ThreadPool(size_t threads = std::thread::hardware_concurrency());
    ~ThreadPool();

    template<class F, class... Args>
    auto enqueue(F&& f, Args&&... args) -> std::future<typename std::invoke_result<F, Args...>::type>;

    template<class F, class... Args>
    auto enqueue_priority(F&& f, Args&&... args) -> std::future<typename std::invoke_result<F, Args...>::type>;

    void wait_idle();
    void clear_queue();

private:
    template<class F, class... Args>
    auto enqueue_impl(bool priority, F&& f, Args&&... args) -> std::future<typename std::invoke_result<F, Args...>::type>;

    std::vector<std::thread> workers;
    std::queue<std::function<void()>> urgent_tasks;
    std::queue<std::function<void()>> tasks;
    size_t active = 0;
    
    std::mutex queue_mutex;
    std::condition_variable condition;
    std::condition_variable idle_condition;
    bool stop;
};

inline ThreadPool::ThreadPool(size_t threads) : stop(false) {
    if (threads == 0) threads = 4;
    for(size_t i = 0; i<threads; ++i)
        workers.emplace_back(
            [this] {
                for(;;) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(this->queue_mutex);
                        this->condition.wait(lock, [this]{ return this->stop || !this->urgent_tasks.empty() || !this->tasks.empty(); });
                        if(this->stop && this->urgent_tasks.empty() && this->tasks.empty())
                            return;
                        if (!this->urgent_tasks.empty()) {
                            task = std::move(this->urgent_tasks.front());
                            this->urgent_tasks.pop();
                        } else {
                            task = std::move(this->tasks.front());
                            this->tasks.pop();
                        }
                        ++this->active;
                    }
                    task();
                    {
                        std::unique_lock<std::mutex> lock(this->queue_mutex);
                        --this->active;
                        if (this->active == 0 && this->urgent_tasks.empty() && this->tasks.empty()) this->idle_condition.notify_all();
                    }
                }
            }
        );
}

template<class F, class... Args>
auto ThreadPool::enqueue_impl(bool priority, F&& f, Args&&... args) -> std::future<typename std::invoke_result<F, Args...>::type> {
    using return_type = typename std::invoke_result<F, Args...>::type;

    auto task = std::make_shared<std::packaged_task<return_type()>>(
            std::bind(std::forward<F>(f), std::forward<Args>(args)...)
        );
        
    std::future<return_type> res = task->get_future();
    {
        std::unique_lock<std::mutex> lock(queue_mutex);
        if(stop)
            throw std::runtime_error("enqueue on stopped ThreadPool");
        if (priority) {
            urgent_tasks.emplace([task](){ (*task)(); });
        } else {
            tasks.emplace([task](){ (*task)(); });
        }
    }
    condition.notify_one();
    return res;
}

template<class F, class... Args>
auto ThreadPool::enqueue(F&& f, Args&&... args) -> std::future<typename std::invoke_result<F, Args...>::type> {
    return enqueue_impl(false, std::forward<F>(f), std::forward<Args>(args)...);
}

template<class F, class... Args>
auto ThreadPool::enqueue_priority(F&& f, Args&&... args) -> std::future<typename std::invoke_result<F, Args...>::type> {
    return enqueue_impl(true, std::forward<F>(f), std::forward<Args>(args)...);
}

inline ThreadPool::~ThreadPool() {
    {
        std::unique_lock<std::mutex> lock(queue_mutex);
        stop = true;
    }
    condition.notify_all();
    for(std::thread &worker: workers)
        worker.join();
}

inline void ThreadPool::wait_idle() {
    std::unique_lock<std::mutex> lock(queue_mutex);
    idle_condition.wait(lock, [this]{ return urgent_tasks.empty() && tasks.empty() && active == 0; });
}

inline void ThreadPool::clear_queue() {
    std::unique_lock<std::mutex> lock(queue_mutex);
    std::queue<std::function<void()>> empty_urgent;
    std::queue<std::function<void()>> empty_normal;
    std::swap(urgent_tasks, empty_urgent);
    std::swap(tasks, empty_normal);
    if (active == 0) idle_condition.notify_all();
}
