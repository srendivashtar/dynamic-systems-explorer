add_executable(screenshot_varied
    screenshot_varied.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/complex_fractal.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/pendulum_phase_space.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/fractal_formula.cpp
    ${CMAKE_SOURCE_DIR}/src/render/shader_compiler.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
)
target_include_directories(screenshot_varied PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(screenshot_varied PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(screenshot_all
    screenshot_all.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/lorenz.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/double_pendulum.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/complex_fractal.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/pendulum_phase_space.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/fractal_formula.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_simulator.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_layer_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_economy.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_colony.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/shader_compiler.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
    ${CMAKE_SOURCE_DIR}/src/render/gpu_renderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/trajectory_renderer.cpp
    ${CMAKE_SOURCE_DIR}/src/sim/integrator.cpp
    ${CMAKE_SOURCE_DIR}/src/export/screenshot.cpp
    ${CMAKE_SOURCE_DIR}/src/export/csv_export.cpp
)
target_include_directories(screenshot_all PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(screenshot_all PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(all_systems_test
    all_systems_test.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/lorenz.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/double_pendulum.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/complex_fractal.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/pendulum_phase_space.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/fractal_formula.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_simulator.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_layer_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_economy.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_colony.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/shader_compiler.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
    ${CMAKE_SOURCE_DIR}/src/render/gpu_renderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/trajectory_renderer.cpp
    ${CMAKE_SOURCE_DIR}/src/sim/integrator.cpp
    ${CMAKE_SOURCE_DIR}/src/export/screenshot.cpp
    ${CMAKE_SOURCE_DIR}/src/export/csv_export.cpp
)
target_include_directories(all_systems_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(all_systems_test PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(medieval_test
    medieval_test.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_economy.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
)
target_include_directories(medieval_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(medieval_test PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(bee_colony_test
    bee_colony_test.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_colony.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
)
target_include_directories(bee_colony_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(bee_colony_test PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(diagnostic_test
    diagnostic_test.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/lorenz.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/double_pendulum.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/complex_fractal.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/pendulum_phase_space.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/fractal_formula.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_simulator.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_layer_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_economy.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_colony.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/shader_compiler.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
    ${CMAKE_SOURCE_DIR}/src/render/gpu_renderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/trajectory_renderer.cpp
    ${CMAKE_SOURCE_DIR}/src/sim/integrator.cpp
    ${CMAKE_SOURCE_DIR}/src/export/screenshot.cpp
    ${CMAKE_SOURCE_DIR}/src/export/csv_export.cpp
)
target_include_directories(diagnostic_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(diagnostic_test PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(visual_sweep
    visual_sweep.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_simulator.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_layer_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_economy.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_colony.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
)
target_include_directories(visual_sweep PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(visual_sweep PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(render_analysis
    render_analysis.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_simulator.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_layer_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_economy.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_colony.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
)
target_include_directories(render_analysis PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(render_analysis PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(island_integration_test
    island_integration_test.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_simulator.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_layer_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_economy.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_colony.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
)
target_include_directories(island_integration_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(island_integration_test PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)

add_executable(island_diagnostic
    island_diagnostic.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_simulator.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_layer_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_economy.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/medieval_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_colony.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/bee_shaders.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colormap.cpp
)
target_include_directories(island_diagnostic PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(island_diagnostic PRIVATE imgui_lib implot_lib glad_gl glfw glm::glm stb_lib)
