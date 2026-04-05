cmake_minimum_required(VERSION 3.20)
project(DynamicSystemsExplorer VERSION 0.1.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

FetchContent_Declare(glfw GIT_REPOSITORY https://github.com/glfw/glfw.git GIT_TAG 3.3.9)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(glfw)

FetchContent_Declare(glm GIT_REPOSITORY https://github.com/g-truc/glm.git GIT_TAG 1.0.1)
FetchContent_MakeAvailable(glm)

FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG v1.91.0-docking)
FetchContent_MakeAvailable(imgui)

FetchContent_Declare(implot GIT_REPOSITORY https://github.com/epezent/implot.git GIT_TAG v0.16)
FetchContent_MakeAvailable(implot)

FetchContent_Declare(glad GIT_REPOSITORY https://github.com/Dav1dde/glad.git GIT_TAG v2.0.6 SOURCE_SUBDIR cmake)
FetchContent_MakeAvailable(glad)
glad_add_library(glad_gl REPRODUCIBLE API gl:core=4.3)

FetchContent_Declare(stb GIT_REPOSITORY https://github.com/nothings/stb.git GIT_TAG master)
FetchContent_MakeAvailable(stb)

add_library(imgui_lib STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui_lib PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui_lib PUBLIC glfw glad_gl)

add_library(implot_lib STATIC ${implot_SOURCE_DIR}/implot.cpp ${implot_SOURCE_DIR}/implot_items.cpp)
target_include_directories(implot_lib PUBLIC ${implot_SOURCE_DIR})
target_link_libraries(implot_lib PUBLIC imgui_lib)

add_library(stb_lib INTERFACE)
target_include_directories(stb_lib INTERFACE ${stb_SOURCE_DIR})

add_executable(${PROJECT_NAME}
    src/main.cpp src/app.cpp
    src/systems/lorenz.cpp src/systems/double_pendulum.cpp
    src/systems/complex_fractal.cpp src/systems/pendulum_phase_space.cpp src/systems/fractal_formula.cpp
    src/systems/island_simulator.cpp src/systems/island_layer_shaders.cpp
    src/systems/medieval_economy.cpp src/systems/medieval_shaders.cpp
    src/systems/bee_colony.cpp src/systems/bee_shaders.cpp
    src/sim/integrator.cpp
    src/render/trajectory_renderer.cpp src/render/gpu_renderer.cpp
    src/render/shader_compiler.cpp src/render/colormap.cpp
    src/export/screenshot.cpp src/export/csv_export.cpp
)
target_include_directories(${PROJECT_NAME} PRIVATE src)
target_link_libraries(${PROJECT_NAME} PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

option(PROFILING_TRACY "Enable Tracy" OFF)
option(PROFILING_NSIGHT "Enable Nsight NVTX" OFF)
option(PROFILING_GPU_TIMERS "Enable GL timer queries" OFF)

if(PROFILING_TRACY)
    FetchContent_Declare(tracy GIT_REPOSITORY https://github.com/wolfpld/tracy.git GIT_TAG v0.11.1)
    FetchContent_MakeAvailable(tracy)
    target_link_libraries(${PROJECT_NAME} PRIVATE TracyClient)
    target_compile_definitions(${PROJECT_NAME} PRIVATE PROFILING_TRACY=1 TRACY_ENABLE)
endif()
if(PROFILING_NSIGHT)
    find_path(NVTX_INCLUDE_DIR nvtx3/nvToolsExt.h HINTS "$ENV{CUDA_PATH}/include")
    if(NVTX_INCLUDE_DIR)
        target_include_directories(${PROJECT_NAME} PRIVATE ${NVTX_INCLUDE_DIR})
        target_compile_definitions(${PROJECT_NAME} PRIVATE PROFILING_NSIGHT=1)
    endif()
endif()
if(PROFILING_GPU_TIMERS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE PROFILING_GPU_TIMERS=1)
endif()

option(BUILD_TESTS "Build tests" ON)
if(BUILD_TESTS)
    add_subdirectory(tests)
endif()