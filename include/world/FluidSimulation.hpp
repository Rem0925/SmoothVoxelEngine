#pragma once
#include <cstdint>
#include <vector>
#include <memory>
#include <thread>
#include <atomic>
#include <mutex>
#include <utility>

class World;
class Chunk;

enum class FluidType : uint8_t {
    NONE = 0,
    WATER = 1,
    LAVA = 2
};

struct FluidProperties {
    int tick_rate_ms = 150;                  // Velocidad de propagación en ms (150ms agua, 500ms lava)
    uint8_t max_level = 8;                   // 8 = bloque fuente, 1..7 = flujo decreciente
    uint8_t min_flow_level = 1;              // Nivel mínimo antes de evaporarse/desaparecer
    int flow_distance = 7;                   // Distancia horizontal máxima (7 agua, 3 lava)
    bool can_create_infinite_sources = true; // Si 2 fuentes crean una nueva (agua sí, lava no)
};

struct FluidEdit {
    int x, y, z;
    uint8_t level;
    FluidType type = FluidType::WATER;
    uint8_t solid_block = 255; // != Config::AIR => solidificacion (piedra/cobblestone)
    bool user_triggered = false;
};

class FluidSimulator {
public:
    FluidSimulator(World* world = nullptr);
    ~FluidSimulator();

    void set_world(World* w);
    void start();
    void stop();

    // Activa una celda o sus vecinos para despertar la simulación
    void activate(int wx, int wy, int wz);
    void activate_neighbors(int wx, int wy, int wz);

    // Registra las celdas de agua "inestables" (con aire debajo/al lado, flujo parcial o en borde de chunk)
    // de un chunk para que el simulador las procese. Devuelve false si no hubo espacio y hay que reintentar.
    bool activate_chunk_water(Chunk* chunk);

    // Define el chunk del jugador y el radio de simulacion: fuera de el no se simula agua.
    void set_player_chunk(int pcx, int pcz, int radius);

    // Paso de simulación celular
    void step();

    inline bool is_running() const { return sim_running; }

private:
    World* world = nullptr;
    std::thread sim_thread;
    std::atomic<bool> sim_running{false};
    std::atomic<int> sim_pcx{0};
    std::atomic<int> sim_pcz{0};
    std::atomic<int> sim_radius{1 << 20};
    std::vector<uint64_t> active_cells;
    std::mutex active_mutex;
    int sim_tick_ = 0;

    std::vector<std::shared_ptr<Chunk>> snap_grid_;
    int snap_min_cx_ = 0;
    int snap_min_cz_ = 0;
    int snap_w_ = 0;
    std::vector<uint64_t> to_process_buf_;
    std::vector<FluidEdit> edits_buf_;
    std::vector<uint64_t> next_active_buf_;

    void sim_loop();
    void simulate_water_pass();
    void apply_fluid_edit(const FluidEdit& e);
};
