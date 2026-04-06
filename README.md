# Dynamic Systems Explorer

GPU-accelerated interactive simulator for exploring complex dynamic systems. Built with OpenGL 4.3 compute shaders, ImGui, and ImPlot.

## Systems

### Complex Fractal
Mandelbrot set and 7 fractal variants (Burning Ship, Tricorn, Phoenix, Nova, Collatz, Lyapunov) with custom expression parser. Double-precision deep zoom with auto-scaling iterations.

| | |
|---|---|
| ![Mandelbrot](screenshots/fractal_mandelbrot.png) | ![Seahorse Valley](screenshots/fractal_seahorse.png) |
| *Classic Mandelbrot Set* | *Seahorse Valley (200x zoom)* |
| ![Burning Ship](screenshots/fractal_burning_ship.png) | ![Cubic Mandelbrot](screenshots/fractal_cubic.png) |
| *Burning Ship Fractal* | *Cubic Mandelbrot (n=3)* |
| ![Nova](screenshots/fractal_nova.png) | ![Spiral](screenshots/fractal_spiral.png) |
| *Nova (Newton's Method)* | *Spiral Multibrot (n=2+0.5i)* |
| ![Phoenix](screenshots/fractal_phoenix.png) | ![Tricorn](screenshots/fractal_tricorn.png) |
| *Phoenix Fractal* | *Tricorn (Mandelbar)* |

### N-Pendulum Phase Space
Phase space stability map for 1-10 coupled pendulums. 5 stability measures (flip time, Lyapunov exponent, energy variation, angular velocity, periodicity). Interactive live simulation panel with pendulum animation.

| | |
|---|---|
| ![Flip Time](screenshots/pendulum_flip_time.png) | ![Lyapunov](screenshots/pendulum_lyapunov.png) |
| *Flip Time — classic double pendulum* | *Lyapunov Exponent — chaos measure* |
| ![Asymmetric](screenshots/pendulum_asymmetric.png) | ![Energy](screenshots/pendulum_energy.png) |
| *Asymmetric Arms (L1=0.5, L2=1.5)* | *Energy Variation* |
| ![Spinning](screenshots/pendulum_spinning.png) | ![Periodicity](screenshots/pendulum_periodicity.png) |
| *Initial Angular Velocity (ω₁=2)* | *Periodicity — return to start* |
| ![Heavy](screenshots/pendulum_heavy.png) | ![Velocity](screenshots/pendulum_velocity.png) |
| *Lyapunov with Heavy Mass (m₂=5)* | *Final Angular Velocity* |

### Tropical Island Ecosystem
12-layer physically-based island simulation on a Sipadan-style volcanic seamount:
- **Ocean**: shallow-water equations, thermohaline circulation, tidal cycle, wave refraction, upwelling
- **Atmosphere**: trade winds, orographic rain, tropical cyclones, thunderstorm cells, day/night cycle
- **Terrestrial**: soil hydrology, 6 vegetation types with succession/fire/spread, predator-prey fauna
- **Marine**: coral reef with bleaching model, 4 pelagic species groups, seagrass beds

3D ray-marched view with volumetric clouds, Fresnel water, procedural tree/coral detail.

![Island Ecosystem](screenshots/island_terrain.png)

### Medieval Economy
Procedural England-like landmass with ~200 settlements connected by roads and rivers:
- **Production**: arable farming, pastoral, forestry, mining, fishing
- **Economy**: market pricing, merchant trade, coastal shipping, taxation
- **Crafting**: wool to cloth, iron to tools, barley to ale
- **Social**: knowledge spread, culture, plague/disease, feudal hierarchy
- **Events**: bad harvests, innovation, market charters, swarming

8 visualization modes including trade flow animation and feudal territory map.

![Medieval Economy](screenshots/medieval_terrain.png)

### Bee Colony
GPU particle simulation of up to 50,000 bees on a 256x256 honeycomb grid:
- **9 bee roles**: forager, nurse, builder, guard, heater, scout, queen, drone, larva
- **Hive management**: player controls role ratios, temperature targets, foraging range
- **Lifecycle**: egg to larva to pupa to adult, seasonal reproduction
- **Events**: wasp/bear attacks, varroa mite, swarming, robbing
- **Live graphs**: population, honey reserves, temperature, role distribution

![Bee Colony](screenshots/bee_colony_hive.png)

## Building

Requires:
- CMake 3.20+
- C++20 compiler (MSVC 2022 / GCC 12+ / Clang 15+)
- OpenGL 4.3 capable GPU

```bash
mkdir build && cd build
cmake .. -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release
```

On Windows with Visual Studio Build Tools:
```bash
# From VS Developer Command Prompt
mkdir build && cd build
cmake .. -G "Visual Studio 17 2022" -A x64
cmake --build . --config Release
```

## Dependencies (auto-fetched by CMake)

- [GLFW](https://github.com/glfw/glfw) 3.3.9 — windowing
- [GLM](https://github.com/g-truc/glm) 1.0.1 — math
- [Dear ImGui](https://github.com/ocornut/imgui) 1.91.0 (docking) — UI
- [ImPlot](https://github.com/epezent/implot) 0.16 — graphs
- [Glad](https://github.com/Dav1dde/glad) 2.0.6 — GL loader
- [stb](https://github.com/nothings/stb) — image I/O

## Controls

| Key/Mouse | Action |
|-----------|--------|
| System dropdown | Switch between simulators |
| Scroll | Zoom |
| Drag | Pan / Orbit (3D) |
| WASD | Pan camera (Island 3D) |
| Ctrl+Scroll | Adjust parameters |
| Space | Launch simulation (Pendulum) |
| Backspace | Clear simulations (Pendulum) |
| Play/Pause | Start/stop simulation |
| Step | Advance one tick |

## License

MIT
