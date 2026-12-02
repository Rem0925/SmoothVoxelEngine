# SmoothVoxelEngine

Motor voxel híbrido escrito en **C++17** con **raylib**, **OpenGL 3.3 Core** y **WebGPU Compute (`wgpu-native`)**, que combina terreno orgánico suave mediante **Marching Cubes** con bloques de construcción, iluminación voxel dual, fluidos continuos, fauna/mobs low-poly y supervivencia completa a **20 TPS**.

---

## Características Principales

### Terreno, Renderizado y GPU Compute
- **Marching Cubes Dual (CPU + GPU Compute):** Aceleración mediante `compute_marching_cubes.wgsl` sobre **DX12**, **Vulkan** y **OpenGL** (`wgpu-native`) con paridad 1:1 respecto a la implementación en CPU.
- **Vértices empaquetados (28B) y Batching:** Un único VAO/VBO/EBO por pase (`solid`, `plants`, `trans`, `water`) con deduplicación e indexado `uint16_t`.
- **Oclusión por Sub-Chunks (`16×16×16`):** Grafo de visibilidad BFS 3D que descarta sub-chunks ocultos bajo tierra sin afectar la iluminación ni los fluidos.
- **Iluminación Voxel Dual:** Propagación BFS de luz solar (4 bits) y luz de bloques/antorchas/lava (4 bits), ciclo dinámico de día/noche y bruma por bioma.
- **Shaders personalizados:**
  - `terrain_solid.fs` / `terrain.fs`: Sombreado plano estilizado, cutout de vegetación con movimiento de viento y tintes mezclados por bioma.
  - `water.fs` / `water.vs`: Agua estilo *toon* con espuma en orillas (SDF), cáusticas Voronoi y oscurecimiento en cuevas; lava emisiva con corteza basáltica y grietas incandescentes.

### Fluidos y Mundo
- **Simulación asíncrona de agua y lava (`FluidSimulator`):** Agua con alcance 7 y fuentes infinitas; lava viscosa con alcance 3, emisión de luz 15, pozos en cuevas profundas y solidificación en piedra/adoquín al entrar en contacto con agua.
- **Persistencia SQLite WAL + Compresión `SVE1`:** Guardado asíncrono de chunks comprimidos sin pérdida (SoA + RLE, retrocompatible con blobs sin comprimir), cofres, hornos (con cocción de minerales y carne) y datos del jugador (`player.json`).

### Supervivencia, Mobs y Combate
- **Mobs 3D low-poly orgánicos:**
  - **Hostiles:** `Zombie` (*Caminante Musgoso*, arde al sol) y `Slime` (*Gota Gelatinosa* translúcida en tamaños `3 / 2 / 1` que se divide al morir), con rango de detección con histéresis y spawning nocturno/en cuevas.
  - **Fauna pasiva diurna:** `Ciervo`, `Oveja` y `Jabalí` en manadas naturales con huida al recibir daño y drops (`Carne Cruda` cocinable a `Carne Asada`, `Lana`, `Cuero`, `Bola de Slime`).
- **Combate estilo Minecraft 1.9+:** Cooldown específico por herramienta/arma con barra indicadora bajo la mira, descenso del *viewmodel*, daño escalado, golpes críticos en caída, *knockback*, audios dedicados de golpe/muerte y animación de caída lateral al morir.
- **Herramientas, Crafteo y Menús:** Picos, hachas, palas, espadas y **Martillo** (modos *Aplanar* y *Densidad*), recetas data-driven en `assets/data/`, soporte para **Resource Packs**, menú principal con panorama real 360° y selector de mundos con semilla configurable.

---

## Requisitos
- **CMake** `3.15+` y **Ninja** (o Make).
- Compilador compatible con **C++17** (GCC/MinGW-w64, Clang o MSVC).
- **raylib** y **wgpu-native** (CMake los descarga automáticamente mediante `FetchContent` si no están en el sistema).

---

## Compilación y Ejecución

```bash
git clone https://github.com/Rem0925/SmoothVoxelEngine.git
cd SmoothVoxelEngine
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Ejecutar desde la carpeta `build/` (donde CMake copia automáticamente `assets/`):

```bash
cd build
./SmoothVoxelEngine_CPP
```

### Flags de línea de comandos
- `--verify-codec`: Ejecuta el auto-test de compresión/descompresión `SVE1` sin pérdida.
- `--verify-gpu-mc --backend=dx12|vulkan|gl`: Verifica paridad 1:1 CPU vs GPU Compute Marching Cubes.
- `--gpu-info` / `--gpu-test`: Muestra adaptadores detectados y prueba compute básica de WebGPU.
- `--cpu-meshing`: Fuerza mallado en CPU.
- `--capture-panorama`: Captura las 6 caras del panorama 360° en `assets/panorama/`.

---

## Controles y Comandos

### Controles
- **W, A, S, D**: Moverse (`Shift` izquierdo para correr)
- **Espacio**: Saltar / Nadar hacia arriba
- **Mouse**: Mirar alrededor
- **Click Izquierdo**: Atacar mobs / Minar bloques (slot 0) / Colocar bloques (slots 1–9)
- **Click Derecho**: Interactuar (cofre, horno, mesa de crafteo, puerta), recoger/verter líquidos, comer, alternar modo del Martillo (`R` o click derecho)
- **Q**: Soltar ítem o herramienta equipada
- **E**: Abrir inventario | **1–9 / Rueda**: Seleccionar slot
- **T / `/`**: Abrir chat / comandos
- **F3 / F9**: Overlay de depuración / Límites de chunks (`F3+G`)
- **ESC**: Menú de pausa

### Comandos de chat
- `/time set <day|night|sunrise|sunset>`
- `/tp <x> <y> <z>`
- `/give <block_id> [cant]` | `/give item <id> [cant]` | `/give tool <tipo> <tier>`
- `/summon <zombie|slime [1-3]|deer|sheep|boar>` | `/killmobs`
- `/rd <2-24>` | `/spectator` | `/chunks` | `/help`
