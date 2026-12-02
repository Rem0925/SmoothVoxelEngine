#include "data/DatabaseIO.hpp"
#include "data/ChunkCodec.hpp"
#include <cstring>

DatabaseIO::DatabaseIO() {
    worker = std::thread(&DatabaseIO::worker_loop, this);
}

DatabaseIO::~DatabaseIO() {
    {
        std::unique_lock<std::mutex> lock(queue_mutex);
        stop = true;
    }
    condition.notify_one();
    if (worker.joinable()) {
        worker.join();
    }
    close_reader();
}

void DatabaseIO::close_reader() {
    {
        std::lock_guard<std::mutex> lock(reader_mutex_);
        if (reader_db_) {
            sqlite3_close(reader_db_);
            reader_db_ = nullptr;
        }
    }
    {
        std::lock_guard<std::mutex> lock(index_mutex_);
        saved_chunks_.clear();
    }
}

void DatabaseIO::init_world_index(const std::string& db_path, sqlite3* main_db) {
    close_reader();

    if (main_db) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(main_db, "SELECT cx, cz FROM chunks", -1, &stmt, 0) == SQLITE_OK) {
            std::lock_guard<std::mutex> lock(index_mutex_);
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                int cx = sqlite3_column_int(stmt, 0);
                int cz = sqlite3_column_int(stmt, 1);
                saved_chunks_.insert(pack_coord(cx, cz));
            }
            sqlite3_finalize(stmt);
        }
    }

    std::lock_guard<std::mutex> lock(reader_mutex_);
    if (sqlite3_open_v2(db_path.c_str(), &reader_db_, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        if (reader_db_) {
            sqlite3_close(reader_db_);
            reader_db_ = nullptr;
        }
    }
}

bool DatabaseIO::has_saved_chunk(int cx, int cz) const {
    std::lock_guard<std::mutex> lock(index_mutex_);
    return saved_chunks_.find(pack_coord(cx, cz)) != saved_chunks_.end();
}

void DatabaseIO::mark_chunk_saved(int cx, int cz) {
    std::lock_guard<std::mutex> lock(index_mutex_);
    saved_chunks_.insert(pack_coord(cx, cz));
}

bool DatabaseIO::load_chunk_voxels(int cx, int cz, Config::VoxelData* out_voxels, int total_blocks) {
    if (!out_voxels || !has_saved_chunk(cx, cz)) return false;

    std::lock_guard<std::mutex> lock(reader_mutex_);
    sqlite3* handle = reader_db_ ? reader_db_ : db;
    if (!handle) return false;

    bool loaded = false;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT chunk_data FROM chunks WHERE cx = ? AND cz = ?";
    if (sqlite3_prepare_v2(handle, sql, -1, &stmt, 0) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, cx);
        sqlite3_bind_int(stmt, 2, cz);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const void* blob = sqlite3_column_blob(stmt, 0);
            int bytes = sqlite3_column_bytes(stmt, 0);
            if (ChunkCodec::is_compressed(blob, static_cast<size_t>(bytes))) {
                loaded = ChunkCodec::decompress(blob, static_cast<size_t>(bytes), out_voxels, static_cast<size_t>(total_blocks));
            } else if (bytes == total_blocks * static_cast<int>(sizeof(Config::VoxelData))) {
                std::memcpy(out_voxels, blob, static_cast<size_t>(bytes));
                loaded = true;
            } else if (bytes == total_blocks * static_cast<int>(sizeof(float) + sizeof(uint8_t))) {
                const float* old_d = static_cast<const float*>(blob);
                const uint8_t* old_b = reinterpret_cast<const uint8_t*>(static_cast<const char*>(blob) + total_blocks * sizeof(float));
                for (int i = 0; i < total_blocks; ++i) {
                    out_voxels[i].density = old_d[i];
                    out_voxels[i].block = old_b[i];
                    out_voxels[i].water = 0;
                }
                loaded = true;
            }
        }
        sqlite3_finalize(stmt);
    }
    return loaded;
}

void DatabaseIO::enqueue(std::function<void()> task) {
    {
        std::unique_lock<std::mutex> lock(queue_mutex);
        tasks.push(std::move(task));
    }
    condition.notify_one();
}

void DatabaseIO::wait_idle() {
    while (true) {
        std::unique_lock<std::mutex> lock(queue_mutex);
        if (tasks.empty() && active_tasks == 0) {
            break;
        }
        lock.unlock();
        std::this_thread::yield();
    }
}

void DatabaseIO::worker_loop() {
    while (true) {
        std::vector<std::function<void()>> batch;
        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            condition.wait(lock, [this] { return stop || !tasks.empty(); });
            if (stop && tasks.empty()) {
                return;
            }
            constexpr size_t BATCH_SIZE = 32;
            while (!tasks.empty() && batch.size() < BATCH_SIZE) {
                batch.push_back(std::move(tasks.front()));
                tasks.pop();
                active_tasks++;
            }
        }

        if (db && batch.size() > 1) {
            sqlite3_exec(db, "BEGIN TRANSACTION;", 0, 0, 0);
        }
        for (auto& task : batch) {
            task();
        }
        if (db && batch.size() > 1) {
            sqlite3_exec(db, "COMMIT;", 0, 0, 0);
        }
        active_tasks -= static_cast<int>(batch.size());
    }
}
