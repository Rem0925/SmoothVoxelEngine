#pragma once
#include <functional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <atomic>
#include <future>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include <memory>
#include <cstdint>
#include "core/sqlite3.h"
#include "core/Config.hpp"

extern sqlite3* db;

class DatabaseIO {
public:
    static DatabaseIO& get() {
        static DatabaseIO instance;
        return instance;
    }

    void enqueue(std::function<void()> task);
    
    template<class F, class... Args>
    auto enqueue_with_future(F&& f, Args&&... args) -> std::future<typename std::invoke_result<F, Args...>::type> {
        using return_type = typename std::invoke_result<F, Args...>::type;
        auto task = std::make_shared<std::packaged_task<return_type()>>(
            std::bind(std::forward<F>(f), std::forward<Args>(args)...)
        );
        std::future<return_type> res = task->get_future();
        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            tasks.push(QueuedTask{ [task]() { (*task)(); } });
        }
        condition.notify_one();
        return res;
    }

    void wait_idle();

    void init_world_index(const std::string& db_path, sqlite3* main_db);
    void close_reader();
    bool has_saved_chunk(int cx, int cz) const;
    void mark_chunk_saved(int cx, int cz);
    void save_chunk_blob(int cx, int cz, std::vector<uint8_t> compressed_blob);
    bool load_chunk_voxels(int cx, int cz, Config::VoxelData* out_voxels, int total_blocks);
    static bool atomic_write_file(const std::string& path, const std::string& content);

private:
    struct PendingBlob {
        uint64_t seq = 0;
        std::shared_ptr<const std::vector<uint8_t>> data;
    };

    struct QueuedTask {
        std::function<void()> fn;
        bool has_pending_key = false;
        uint64_t pending_key = 0;
        uint64_t pending_seq = 0;
    };

    static uint64_t pack_coord(int cx, int cz) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cz);
    }

    DatabaseIO();
    ~DatabaseIO();

    void worker_loop();

    std::thread worker;
    std::queue<QueuedTask> tasks;
    std::mutex queue_mutex;
    std::condition_variable condition;
    std::condition_variable idle_cv_;
    std::atomic<bool> stop{false};
    int active_tasks{0};

    mutable std::mutex index_mutex_;
    std::unordered_set<uint64_t> saved_chunks_;
    std::unordered_map<uint64_t, PendingBlob> pending_blobs_;
    uint64_t pending_seq_{0};
    std::mutex reader_mutex_;
    sqlite3* reader_db_ = nullptr;
};
