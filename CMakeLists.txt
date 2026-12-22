cmake_minimum_required(VERSION 3.15)
project(SmoothVoxelEngine_CPP VERSION 1.0 LANGUAGES C CXX)

# Build optimizado por defecto (evita el modo debug sin -O2/-O3)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Rutas de inclusión
include_directories(include)

include(FetchContent)

# Buscar Raylib (asumiendo que está instalado en el sistema, ej. via apt, brew o vcpkg)
find_package(raylib QUIET)

if (NOT raylib_FOUND)
    message(STATUS "Raylib no encontrado en el sistema. Descargando mediante FetchContent...")
    FetchContent_Declare(
        raylib
        GIT_REPOSITORY https://github.com/raysan5/raylib.git
        GIT_TAG        master
    )
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_GAMES    OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(raylib)
endif()

# Descargar wgpu-native (DX12 / Vulkan / OpenGL) para C++
if(WIN32)
    set(WGPU_ZIP wgpu-windows-x86_64-gnu-release.zip)
else()
    set(WGPU_ZIP wgpu-linux-x86_64-release.zip)
endif()
FetchContent_Declare(
    wgpu_native
    URL https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.1.1/${WGPU_ZIP}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(wgpu_native)


set(SOURCES
    src/core/sqlite3.c
    src/core/AudioManager.cpp
    src/gpu/GpuContext.cpp
    src/gpu/GpuMarchingCubes.cpp
    src/world/Chunk.cpp
    src/world/World.cpp
    src/world/FluidSimulation.cpp
    src/world/VoxelLighting.cpp
    src/world/MarchingCubes.cpp
    src/generation/Biome.cpp
    src/generation/Caves.cpp
    src/generation/Noise.cpp
    src/generation/StructureSystem.cpp
    src/data/BlockRegistry.cpp
    src/data/TextureAtlasManager.cpp
    src/data/DatabaseIO.cpp
    src/data/ChunkCodec.cpp
    src/data/MobRegistry.cpp
    src/gameplay/ItemDrop.cpp
    src/gameplay/ItemModel3D.cpp
    src/gameplay/CommandHandler.cpp
    src/gameplay/MobSystem.cpp
    src/gameplay/PlayerPhysics.cpp
    src/gameplay/PlayerSaveData.cpp
    src/ui/UI.cpp
    src/ui/UIInventory.cpp
    src/ui/UICrafting.cpp
    src/ui/UIDrawing.cpp
    src/ui/Chat.cpp
    src/ui/MenuManager.cpp
    src/ui/MenuMain.cpp
    src/ui/MenuWorlds.cpp
    src/ui/MenuPause.cpp
    src/ui/MenuOptions.cpp
    src/ui/KenneyUI.cpp
    src/ui/DebugOverlay.cpp
    src/rendering/Raycast.cpp
    src/rendering/Skybox.cpp
    src/rendering/Viewmodel.cpp
    src/rendering/ArticulatedMesh.cpp
    src/rendering/BlockHighlight.cpp
    src/rendering/CelestialRenderer.cpp
    src/rendering/ChunkDebugDraw.cpp
    src/rendering/CozyParticles.cpp
    src/rendering/PixelArtRenderer.cpp
    src/cli/CliTools.cpp
    src/main.cpp
)

# Definir el ejecutable principal
add_executable(${PROJECT_NAME} ${SOURCES})

find_package(OpenGL REQUIRED)

target_include_directories(${PROJECT_NAME} PRIVATE "${wgpu_native_SOURCE_DIR}/include")

if(WIN32)
    set(WGPU_LINK "${wgpu_native_SOURCE_DIR}/lib/libwgpu_native.dll.a")
else()
    set(WGPU_LINK "${wgpu_native_SOURCE_DIR}/lib/libwgpu_native.a" dl pthread m)
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE raylib OpenGL::GL ${WGPU_LINK})

if(WIN32)
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${wgpu_native_SOURCE_DIR}/lib/wgpu_native.dll"
    "$<TARGET_FILE_DIR:${PROJECT_NAME}>/wgpu_native.dll"
)
endif()
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/assets"
    "$<TARGET_FILE_DIR:${PROJECT_NAME}>/assets"
)
