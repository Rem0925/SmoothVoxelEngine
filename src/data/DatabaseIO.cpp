#include "data/DatabaseIO.hpp"
#include "data/ChunkCodec.hpp"
#include <cstring>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
extern "C" __declspec(dllimport) int __stdcall MoveFileExW(const wchar_t*, const wchar_t*, unsigned long);
static constexpr unsigned long kMoveFileReplaceExisting = 0x00000001UL;
static constexpr unsigned long kMoveFileWriteThrough    = 0x00000008UL;
#endif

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
        pending_blobs_.clear();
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
    } else {
        sqlite3_busy_timeout(reader_db_, 3000);
    }
}

bool DatabaseIO::has_saved_chunk(int cx, int cz) const {
    std::lock_guard<std::mutex> lock(index_mutex_);
    uint64_t key = pack_coord(cx, cz);
    return pending_blobs_.find(key) != pending_blobs_.end()
        || saved_chunks_.find(key) != saved_chunks_.end();
}

void DatabaseIO::mark_chunk_saved(int cx, int cz) {
    std::lock_guard<std::mutex> lock(index_mutex_);
    saved_chunks_.insert(pack_coord(cx, cz));
}

void DatabaseIO::save_chunk_blob(int cx, int cz, std::vector<uint8_t> compressed_blob) {
    uint64_t key = pack_coord(cx, cz);
    auto shared_blob = std::make_shared<const std::vector<uint8_t>>(std::move(compressed_blob));
    uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lock(index_mutex_);
        seq = ++pending_seq_;
        saved_chunks_.insert(key);
        pending_blobs_[key] = PendingBlob{ seq, shared_blob };
    }

    QueuedTask qt;
    qt.has_pending_key = true;
    qt.pending_key = key;
    qt.pending_seq = seq;
    qt.fn = [cx, cz, shared_blob]() {
        if (!db) return;
        sqlite3_stmt* stmt = nullptr;
        const char* sql = "INSERT OR REPLACE INTO chunks (cx, cz, chunk_data) VALUES (?, ?, ?)";
        if (sqlite3_prepare_v2(db, sql, -1, &stmt, 0) == SQLITE_OK) {
            sqlite3_bind_int(stmt, 1, cx);
            sqlite3_bind_int(stmt, 2, cz);
            sqlite3_bind_blob(stmt, 3, shared_blob->data(), static_cast<int>(shared_blob->size()), SQLITE_TRANSIENT);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    };
    {
        std::unique_lock<std::mutex> lock(queue_mutex);
        tasks.push(std::move(qt));
    }
    condition.notify_one();
}

bool DatabaseIO::load_chunk_voxels(int cx, int cz, Config::VoxelData* out_voxels, int total_blocks) {
    if (!out_voxels) return false;

    std::shared_ptr<const std::vector<uint8_t>> pending_blob;
    bool in_db_index = false;
    {
        std::lock_guard<std::mutex> lock(index_mutex_);
        uint64_t key = pack_coord(cx, cz);
        auto pit = pending_blobs_.find(key);
        if (pit != pending_blobs_.end()) {
            pending_blob = pit->second.data;
        } else {
            in_db_index = (saved_chunks_.find(key) != saved_chunks_.end());
        }
    }

    if (pending_blob) {
        if (ChunkCodec::is_compressed(pending_blob->data(), pending_blob->size())) {
            return ChunkCodec::decompress(pending_blob->data(), pending_blob->size(), out_voxels, static_cast<size_t>(total_blocks));
        }
        return false;
    }
    if (!in_db_index) return false;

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

bool DatabaseIO::atomic_write_file(const std::string& path, const std::string& content) {
    try {
        namespace fs = std::filesystem;
        fs::path dst_path(path);
        if (dst_path.has_parent_path()) {
            fs::create_directories(dst_path.parent_path());
        }
        fs::path tmp_path(path + ".tmp");
        {
            std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
            if (!out.is_open()) return false;
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
            out.flush();
            if (!out.good()) {
                out.close();
                std::error_code ec;
                fs::remove(tmp_path, ec);
                return false;
            }
        }
#ifdef _WIN32
        if (!MoveFileExW(tmp_path.c_str(), dst_path.c_str(), kMoveFileReplaceExisting | kMoveFileWriteThrough)) {
            std::error_code ec;
            fs::remove(tmp_path, ec);
            return false;
        }
        return true;
#else
        std::error_code ec;
        fs::rename(tmp_path, dst_path, ec);
        if (ec) {
            fs::remove(tmp_path, ec);
            return false;
        }
        return true;
#endif
    } catch (...) {
        return false;
    }
}

void DatabaseIO::enqueue(std::function<void()> task) {
    {
        std::unique_lock<std::mutex> lock(queue_mutex);
        tasks.push(QueuedTask{ std::move(task) });
    }
    condition.notify_one();
}

void DatabaseIO::wait_idle() {
    std::unique_lock<std::mutex> lock(queue_mutex);
    idle_cv_.wait(lock, [this] { return tasks.empty() && active_tasks == 0; });
}

void DatabaseIO::worker_loop() {
    while (true) {
        std::vector<QueuedTask> batch;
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
            if (task.fn) task.fn();
        }
        if (db && batch.size() > 1) {
            sqlite3_exec(db, "COMMIT;", 0, 0, 0);
        }

        // Liberar entradas en vuelo solo despues de hacer COMMIT en SQLite
        {
            bool any_pending = false;
            for (const auto& task : batch) {
                if (task.has_pending_key) { any_pending = true; break; }
            }
            if (any_pending) {
                std::lock_guard<std::mutex> lock(index_mutex_);
                for (const auto& task : batch) {
                    if (!task.has_pending_key) continue;
                    auto it = pending_blobs_.find(task.pending_key);
                    if (it != pending_blobs_.end() && it->second.seq == task.pending_seq) {
                        pending_blobs_.erase(it);
                    }
                }
            }
        }

        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            active_tasks -= static_cast<int>(batch.size());
            if (tasks.empty() && active_tasks == 0) {
                idle_cv_.notify_all();
            }
        }
    }
}
