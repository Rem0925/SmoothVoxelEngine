# Smooth Voxel Engine - Contexto y Arquitectura para IA (AI Context)

## Proposito de este archivo
Este documento describe la arquitectura real y actualizada de **SmoothVoxelEngine**, sirviendo como mapa tecnico para cualquier desarrollador o asistente de IA que necesite entender, extender o depurar sus sistemas.

---

## REGLA OBLIGATORIA DE GIT (RAMA DE TRABAJO)

Este proyecto se desarrolla en una rama exclusiva para la version de pixel art 3D:

- Remoto: `https://github.com/Rem0925/SmoothVoxelEngine.git`
- Rama de trabajo: **`pixel-art-3d`**
- Esta rama parte de `main` y contiene la integracion de texel splatting (pixel art 3D) sobre SmoothVoxelEngine.
- **Todo** cambio, commit y push debe hacerse unicamente en `pixel-art-3d`.
- **Prohibido** hacer push, force-push, merge, rebase o commits directos a `main`, `Pruebas` o cualquier otra rama.
- **Prohibido** abrir o fusionar Pull Requests hacia `main` sin autorizacion explicita del usuario.
- **Prohibido** usar `git push --all`, `git push --mirror` o cualquier comando que publique otras ramas.
- Antes de cualquier operacion de escritura en Git, verificar la rama actual con `git branch --show-current`. Si no es `pixel-art-3d`, detenerse y avisar al usuario.

---

## Estructura del Proyecto

```
SmoothVoxelEngine/
├── include/
│   ├── core/
│   │   ├── AudioManager.hpp         # Audio 3D/SFX por tipo de bloque y estado del jugador
│   │   ├── Config.hpp               # Constantes, BlockID, ItemID, seed dinamico, distancia render/sim
│   │   ├── ThreadPool.hpp           # Pool de hilos trabajador para generacion y remesh de chunks
│   │   ├── json.hpp                 # nlohmann::json single-header
│   │   └── sqlite3.h                # Cabecera SQLite embebida
│   ├── data/
│   │   ├── BlockRegistry.hpp        # Carga data-driven desde assets/data/{blocks,items,tools,recipes,mobs}
│   │   ├── ChunkCodec.hpp           # Compresion binaria sin perdida SVE1 (SoA + RLE) y --verify-codec
│   │   ├── DatabaseIO.hpp           # Lectura/escritura asincrona SQLite WAL + indice de chunks y contenedores
│   │   ├── MobRegistry.hpp          # Registro data-driven por mob (assets/data/mobs/*.json) + --verify-mobs
│   │   └── ResourcePackManager.hpp  # Atlas dinamico de bloques/items y soporte de resource packs MC
│   ├── gameplay/
│   │   ├── CommandHandler.hpp       # Interprete de comandos (/tp, /time, /give, /summon, /reloadmobs, /killmobs, /rd, /chunks)
│   │   ├── ItemDrop.hpp             # Entidades 3D caidas con fisica, flotacion, stacking y magnetismo
│   │   ├── ItemModel3D.hpp          # Modelos 3D para drops e iconos compuestos
│   │   ├── MobSystem.hpp            # Mobs 3D estilizados (Zombie, Slime), IA, fisicas, combate y drops
│   │   ├── PlayerPhysics.hpp        # Colisiones hibridas (terreno trilineal + cubos), agua y lava
│   │   └── PlayerSaveData.hpp       # Persistencia JSON del jugador (player.json)
│   ├── generation/
│   │   ├── Biome.hpp                # Evaluacion y mezclado continuo de biomas y tintes
│   │   ├── Caves.hpp                # Generador de cuevas 3D interconectadas
│   │   └── Noise.hpp                # PerlinNoise3D + reseed_global_noise(seed)
│   ├── gpu/
│   │   ├── GpuContext.hpp           # Inicializacion wgpu-native (DX12 / Vulkan / OpenGL) multi-GPU
│   │   └── GpuMarchingCubes.hpp     # Pipeline compute WebGPU para Marching Cubes en GPU
│   ├── rendering/
│   │   ├── BlockHighlight.hpp       # Preview holografico de minado, colocacion y martillo
│   │   ├── CelestialRenderer.hpp    # Sol, luna, nubes, skybox shader y uniformes solares
│   │   ├── ChunkDebugDraw.hpp       # Wireframe de bordes de chunks y sub-chunks (F3+G / F9)
│   │   ├── Raycast.hpp              # VoxelRaycastSmooth (terreno suave + cubos/construccion)
│   │   ├── Skybox.hpp               # Cubemap de cielo
│   │   └── Viewmodel.hpp            # Mano y objeto equipado en primera persona
│   ├── ui/
│   │   ├── Chat.hpp                 # Chat de juego y entrada de comandos
│   │   ├── DebugOverlay.hpp         # Overlay F3 (FPS/TPS, GPU/backend, sub-chunks visibles/ocultos, luz)
│   │   ├── MenuMain.hpp             # Pantalla de titulo principal (estilo Minecraft)
│   │   ├── MenuManager.hpp          # Maquina de estados entre menus de titulo y pausa
│   │   ├── MenuOptions.hpp          # Configuracion persistente (distancia de renderizado en settings.json)
│   │   ├── MenuPause.hpp            # Menu de pausa in-game + Guardar y volver al menu principal
│   │   ├── MenuResourcePacks.hpp    # Selector de paquetes de recursos
│   │   ├── MenuTheme.hpp            # Paleta de colores y helpers UI compartidos
│   │   ├── MenuWorlds.hpp           # Selector y creador de mundos con semilla configurable (worlds/*/world.json)
│   │   └── UI.hpp                   # Hotbar, inventario, crafting, cofres, hornos y HUD de supervivencia
│   └── world/
│       ├── Chunk.hpp                # Voxels 8B, mallas empaquetadas 28B, grafo visibilidad sub-chunks, VAOs
│       ├── FluidSimulation.hpp      # Automata celular asincrono de agua y lava + reacciones
│       ├── MarchingCubes.hpp        # Evaluador CPU de Marching Cubes (paridad 1:1 con WGSL)
│       ├── VoxelLighting.hpp        # Iluminacion dual (sol 4-bit + bloque 4-bit) y BFS
│       └── World.hpp                # Ciclo de chunks, BFS de oclusion por sub-chunks y pases de render
├── src/
│   ├── main.cpp                     # Loop principal, ciclo de vida open_world/close_world, 20 TPS, supervivencia
│   └── ...                          # Implementaciones espejo de include/ + UIInventory/UICrafting/UIDrawing
├── assets/
│   ├── data/                        # Configuracion data-driven (blocks/*.json, items/*.json, tools/*.json, recipes/*.json)
│   ├── minecraft/textures/          # Atlas base de bloques y items (incl. water_still, lava_still, buckets)
│   └── shaders/
│       ├── compute_marching_cubes.wgsl # Shader compute WGSL paridad 1:1 con CPU Marching Cubes
│       ├── terrain.vs               # Vertex shader de terreno y plantas (layout compacto 28B + wave foliage)
│       ├── terrain_solid.fs         # Fragment shader de terreno opaco (derivatives relativas a camara, sin blend)
│       ├── terrain.fs               # Fragment shader de plantas/hojas/cristal cutout
│       ├── water_depth.vs/.fs       # Z-prepass ligero de fluidos
│       ├── water.vs/.fs             # Shader cartoon estilizado de agua (SDF orilla, causticas) y lava emisiva
│       └── skybox.vs/.fs            # Cielo dinamico dia/atardecer/noche
└── CMakeLists.txt                   # Build Ninja + w64devkit + Raylib + OpenGL 3.3 + wgpu-native v29.0.1.1
```

---

## Compilacion y Pruebas

```powershell
# Reconfigurar y compilar en Release (PowerShell + MinGW w64devkit + Ninja)
$env:PATH = "C:\w64devkit\bin;" + $env:PATH
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -eq 0) { cmake --build build }

# Verificar paridad 1:1 CPU vs GPU Compute Marching Cubes y codec de chunks
Push-Location build
.\SmoothVoxelEngine_CPP.exe --verify-codec
.\SmoothVoxelEngine_CPP.exe --verify-mobs
.\SmoothVoxelEngine_CPP.exe --verify-gpu-mc --backend=dx12
.\SmoothVoxelEngine_CPP.exe --verify-gpu-mc --backend=vulkan
.\SmoothVoxelEngine_CPP.exe --verify-gpu-mc --backend=gl
Pop-Location
```

Nota de shaders/assets: el ejecutable lee desde su directorio de trabajo (`build/assets/`). `CMakeLists.txt` copia `assets/` automaticamente en `POST_BUILD`.

---

## Sistemas Clave y Arquitectura

### 1. Renderizado Dual: OpenGL 3.3 + WebGPU Compute (`GpuContext`, `GpuMarchingCubes`)
*   **WebGPU Compute (`wgpu-native v29.0.1.1`):** Acelera el pase de Marching Cubes mediante `assets/shaders/compute_marching_cubes.wgsl`, soportando GPUs discretas e integradas sobre DX12, Vulkan y OpenGL, seleccionado via `--backend=` o `SVE_GPU_BACKEND`.
*   **Paridad 1:1 CPU/GPU:** Tanto `src/world/MarchingCubes.cpp` como `compute_marching_cubes.wgsl` usan orden canonico de aristas (`low -> high`), ajuste `mu` en potencia de dos (`1/32768`) y clamp de UVs `[0.006, 0.994]` por triangulo para evitar grietas/pinholes en cuevas.
*   **Vertices empaquetados de 28 bytes (`Chunk.hpp/cpp`):**
    *   `PackedTerrainVertex` (28B): `px,py,pz` (12B) + `uv1` ushort2 (4B) + `ao,sun,blk,flags` ubyte4 (4B) + `rgba` ubyte4 (4B) + `uv2` ushort2 (4B).
    *   `PackedWaterVertex` (28B): `px,py,pz` (12B) + `uv` ushort2 (4B) + `nx,ny,nz,npad` int8x4 (4B; `npad=127` indica **lava**, `0` indica **agua**) + `rgba` ubyte4 (4B) + `sun,blk,depth,openness` ubyte4 (4B).
    *   Cada chunk deduplica vertices e indexa con `uint16_t` en **un unico VAO/VBO/EBO por pase** (`gpu_solid`, `gpu_plants`, `gpu_trans`, `gpu_water`).

### 2. Oclusion Basica de Sub-Chunks (Solo Renderizado)
*   Cada chunk de `16x128x16` se divide en 8 sub-chunks de `16x16x16` (`Config::NUM_SUBCHUNKS = 8`) sin dividir los VAOs: `GpuChunkBuf::sub_ranges[8]` almacena `{first, count}` por sub-chunk dentro del EBO/VBO unico del chunk.
*   **Grafo de Visibilidad (`Chunk::compute_subchunk_visibility`):** Durante `build_mesh_data`, cada sub-chunk calcula un bitmask de 15 bits (`subchunk_vis_graph[s]`) mediante un BFS local `16x16x16` sobre celdas no opacas (solo es opaca una celda cubica opaca o una celda MC con sus 8 esquinas `>= ISO_SURFACE`), indicando que pares de las 6 caras (`±X, ±Y, ±Z`) pueden verse entre si. Por defecto vale `0xFFFF` (todo visible) para evitar falsos descartes mientras carga.
*   **BFS 3D en `World::draw`:** Parte desde el sub-chunk de la camara avanzando de forma monotona horizontalmente (`horiz_dir_mask`) a traves de caras visibles dentro del frustum. Los rangos contiguos visibles del mismo chunk se fusionan en `emit_gpu_buf_masked()` con `glDrawElements`.
*   **Aislamiento estricto:** Esta oclusion actua exclusivamente en `World::draw()`; `VoxelLighting`, `FluidSimulator`, `Raycast` y `PlayerPhysics` siguen procesando el volumen completo sin alterar iluminacion ni fluidos en cuevas cerradas. (En modo espectador noclip dentro de roca solida, la oclusion se desactiva automaticamente).

### 3. Fluidos Continuos: Agua Cartoon y Lava (`FluidSimulation`, `Chunk`, `water.fs`)
*   **Formato de voxel preservado (`8 bytes`):** `Config::VoxelData` mantiene `{float density; uint8_t block; uint8_t water; uint8_t rotation;}` para retrocompatibilidad total con `chunks.db`. Tanto `Config::WATER` (id 7) como `Config::LAVA` (id 32) usan el byte `water` (`1..8` nivel de fluido) diferenciados por `v.block`.
*   **Simulacion asincrona (`FluidSimulator`):**
    *   Simula continuamente dentro de `Config::get_simulation_distance()` (`clamp(RENDER_DISTANCE - 1, 1, 8)` chunks).
    *   **Agua:** tick de `150ms`, alcance horizontal 7 (`decay = 1`), regeneracion de fuentes infinitas (`>=2` fuentes + suelo solido).
    *   **Lava:** tick mas lento (`~450ms`), alcance horizontal 3 (`decay = 2`), sin fuentes infinitas, emision de luz `15` (`assets/data/blocks/lava.json` + `VoxelLighting`), generacion natural en pozos profundos de cuevas (`Y = 3..6`).
    *   **Solidificacion Agua + Lava:** al entrar en contacto en `FluidSimulator`, la lava fuente se convierte en `STONE` y la lava/agua corriente en `COBBLESTONE`.
*   **Renderizado e interaccion:**
    *   **Agua:** malla continua con SDF exacto de orilla (`shoreDist`), profundidad continua, simetria de apertura (`6x6` para escalar espuma en charcos), causticas Voronoi estilo Wind Waker y oscurecimiento real en cuevas (`envLight`).
    *   **Lava:** marcada por vertex con `npad = 127` (`fragIsLava`), superficie viscosa, shader emisivo de magma/corteza basaltica y grietas incandescentes independiente de la oscuridad ambiental.
    *   **Fisica y supervivencia (`PlayerPhysics`, `main.cpp`):** `query_lava_state` aplica flotabilidad viscosa, neblina/tinte naranja sumergido, dano directo por inmersion (`4 HP / 0.45s`), quemadura residual (`3s`, apagable con agua) y recogida/vertido con `ITEM_BUCKET_LAVA` (id 11).

### 4. Loop 20 TPS, Menús y Selector de Mundos con Semilla (`MenuMain`, `MenuWorlds`, `main.cpp`)
*   **Fixed Timestep + Render Libre:** Simulacion de fisicas, hornos, minado, drops y ciclo dia/noche a **20 TPS** con sub-pasos fisicos deterministas de `25ms` e interpolacion por frame (`partial_ticks`).
*   **Distancia de Renderizado Dinamica (`2..24` chunks):** Configurable desde Opciones (persistido en `settings.json`) o chat (`/rd <N>`), con culling por frustum, pre-pase Z de fluidos y ordenamiento front-to-back.
*   **Menu Principal y Selector de Mundos (`MenuMain`, `MenuWorlds`, `MenuManager`):**
    *   Al iniciar, la aplicacion abre en `MENU_MAIN` con un panorama 3D rotatorio real de 360° (`assets/panorama/panorama_0..5.png`, regenerable con `--capture-panorama`), titulo flotante estilo Minecraft y botones *Un Jugador*, *Opciones...* (que contiene *Paquetes de Recursos*) y *Salir del Juego*.
    *   `worlds/<carpeta>/world.json` almacena `name`, `seed` y `last_played`; los mundos antiguos sin `world.json` (ej. `worlds/world1`) conservan `DEFAULT_WORLD_SEED = 414432`.
    *   La pantalla *Crear Nuevo Mundo* acepta semilla numerica, textual (hash FNV-1a estilo Minecraft) o aleatoria.
    *   `Config::WORLD_SEED` es mutable en tiempo de ejecucion y `reseed_global_noise(seed)` reinicializa `PerlinNoise3D g_perlin_gen` al abrir cada mundo.
    *   `open_world()` / `close_world()` en `main.cpp` guardan chunks/cofres/hornos/jugador, detienen `FluidSimulator` y `ThreadPool`, esperan a `DatabaseIO::wait_idle()`, cierran SQLite y liberan la VRAM (`flush_gl_delete_queue`) limpiamente sin fugas al volver al menu principal o cambiar de mundo.

### 5. Compresion de Chunks (`ChunkCodec`), Persistencia de Hornos y Mobs (`MobSystem`)
*   **Compresion sin perdida `SVE1` (`ChunkCodec`):** `Chunk::generate_thread` y `Chunk::save_to_disk` comprimen el arreglo de voxels mediante cabecera `"SVE1"` (8B) + 4 streams *Structure-of-Arrays* con RLE (`block`, `water`, `rotation` en byte-RLE y `density` en word-RLE de 32 bits exacto en bits). `DatabaseIO::load_chunk_voxels` decodifica `"SVE1"` manteniendo retrocompatibilidad completa con blobs sin comprimir (8B/voxel y legado 5B/voxel).
*   **Persistencia de Cofres y Hornos (`main.cpp`, `UICrafting.cpp`):** `save_containers_to_db` / `enqueue_containers_autosave` / `load_containers_from_db` persisten tanto `world_chests` como `world_furnaces` (`input`, `fuel`, `output`, `burn_ticks`, `max_burn_ticks`, `cook_ticks`) en SQLite (tanto en el auto-guardado asincrono de 5s como al cerrar mundo). Al romper un cofre o horno, su contenido cae como `ItemDrop` y se elimina su registro en SQLite. `Cubo de Lava` funciona como combustible de `20000` ticks dejando `Cubo Vacio`.
*   **Mobs 3D Low-Poly Data-Driven y Combate (`MobRegistry`, `MobSystem`):**
    *   **Definicion por archivo (`assets/data/mobs/*.json`):** Cada mob (`zombie.json`, `slime.json`, `deer.json`, `sheep.json`, `boar.json`) vive en su propio JSON escalable con stats, variantes de tamano, audio, drops, spawning ponderado, textura `.png` opcional, paleta de colores y arbol de grupos animados (`biped_leg`, `biped_arm`, `quad_leg`, `graze_head`, `burn_only`, pases `opaque`/`translucent`) compuestos por primitivas `RL_TRIANGLES` (`ellipsoid`, `dome`, `taper`, `cone`, `quad_leg`) con normales geometricas y UVs. Permite agregar/editar mobs en caliente con `/reloadmobs`.
    *   **IA, Fisicas suaves y Anti-apilado:** Muestreo continuo de superficie compartido con `PlayerPhysics` (`step_h = 0.55`, biseccion sobre `sample_density_trilinear`, salto solo ante bloques reales de 1 bloque con `jump_cooldown = 0.85s`), rango de aggro con histeresis para hostiles (`13m/20m` Zombie, `10m/16m` Slime), spawning natural estilo Minecraft en manadas/grupos y cuevas oscuras dentro de los chunks simulados (`Config::get_simulation_distance()`, tope `18/18`, espaciado >= 18m por grupo), animacion de muerte con tinte rojo, caida lateral a 90° (`0.85s`) y humo final, cooldown de combate Minecraft 1.9+ con indicador bajo la mira y descenso del arma, flanqueo al perseguir, resolucion de colisiones mob-vs-mob y mob-vs-jugador, audio dedicado solo para dano/muerte (`assets/audio/mob_*_{hurt,death}.wav`, sin sonidos ambientales), drops propios (`ITEM_RAW_MEAT` cocinable a `ITEM_COOKED_MEAT` en horno, `ITEM_WOOL`, `ITEM_LEATHER`, `ITEM_SLIMEBALL`) y comandos `/summon <mob> [tam]`, `/reloadmobs` y `/killmobs`.
*   **Desaparicion natural de hojas (`World::tick_leaf_decay`):** Al talar troncos (`WOOD` / `BIRCH_WOOD`), `World::set_block` agenda hojas cercanas (`LEAVES` sin bit de persistencia `0x10` en `rotation`, preservado al colocarlas el jugador) para verificar soporte conectado mediante BFS Manhattan-7 hacia troncos; las hojas huerfanas desaparecen gradualmente (hasta `3` por tick), propagan a vecinas, sueltan particulas de follaje y pueden dropear `Manzana` (5%) o `Palo` (4%).
