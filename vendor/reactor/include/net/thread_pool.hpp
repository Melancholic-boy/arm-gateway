#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace net {

class PoolFull : public std::runtime_error {
public:
    PoolFull() : std::runtime_error("task queue is full") {}
};

class PoolClosed : public std::runtime_error {
public:
    PoolClosed() : std::runtime_error("thread pool is closed") {}
};

class ThreadPool {
public:
    ThreadPool(std::size_t threads, std::size_t max_pending)
        : max_pending_(max_pending)
    {
        if (threads == 0 || max_pending == 0) {
            throw std::invalid_argument("threads and max_pending must be positive");
        }
        workers_.reserve(threads);
        try {
            for (std::size_t i = 0; i < threads; ++i) {
                workers_.emplace_back([this] { workerLoop(); });
            }
        } catch (...) {
            // 构造失败时析构函数不会执行，必须回收已创建的线程。
            close();
            join();
            throw;
        }
    }

    ~ThreadPool()
    {
        close();
        join();
    }

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // 参数保存在任务中；需要显式共享引用时使用 std::ref。
    template<class F, class... Args>
    auto enqueue(F&& function, Args&&... args)
        -> std::future<std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>>
    {
        using Result = std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>;
        auto call = [function = std::forward<F>(function),
                     arguments = std::make_tuple(std::forward<Args>(args)...)]() mutable
                    -> Result {
            return std::apply(std::move(function), std::move(arguments));
        };
        auto job = std::make_shared<std::packaged_task<Result()>>(std::move(call));
        auto result = job->get_future();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_) throw PoolClosed();
            if (tasks_.size() >= max_pending_) throw PoolFull();
            tasks_.emplace([job] { (*job)(); });
        }
        condition_.notify_one();
        return result;
    }

    // 拒绝新提交；工作线程继续处理已经排队的任务。
    void close()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        condition_.notify_all();
    }

    // 仅取消尚未取走的任务；对应 future 将报告 broken_promise。
    std::size_t cancelPending()
    {
        std::queue<std::function<void()>> cancelled;
        std::size_t count;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            count = tasks_.size();
            tasks_.swap(cancelled);
        }
        // 在锁外销毁任务捕获的资源。
        return count;
    }

    // 由拥有者调用：先 close，再 join；不要从本池工作线程调用。
    // join 可以重复调用，但不能由多个线程同时调用。
    void join()
    {
        for (auto& worker : workers_) {
            if (!worker.joinable()) continue;
            if (worker.get_id() == std::this_thread::get_id()) {
                throw std::logic_error("a worker cannot join its own thread pool");
            }
            worker.join();
        }
    }

private:
    void workerLoop()
    {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                condition_.wait(lock, [this] { return closed_ || !tasks_.empty(); });
                if (closed_ && tasks_.empty()) return;
                task = std::move(tasks_.front());
                tasks_.pop();
            }
            task(); // packaged_task 将业务异常保存到 future 中。
        }
    }

    const std::size_t max_pending_;
    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> tasks_;
    std::mutex mutex_;
    std::condition_variable condition_;
    bool closed_ = false;
};

} // namespace net
