# Island Simulator Phase 2 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add ocean mid/deep and atmosphere mid/upper layers with rain coupling and temporal interpolation, bringing the island simulator to 7 active layers (terrain + 6 dynamic).

**Architecture:** Four new GLSL shader bodies added to `island_layer_shaders.cpp`. The `compileLayer` switch and `dispatchLayer` texture bindings in `island_simulator.cpp` are extended to handle the new layers. The composite shader gets new display mode branches. Temporal interpolation for slow-updating layers (atmo upper at 20 ticks) is added to prevent visible jerks.

**Tech Stack:** C++20, OpenGL 4.3 compute shaders (GLSL 430, float only), ImGui

**Build command:** `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`

**Project root:** `C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer`

---

## Task 1: Add 4 new layer shader bodies

**Files:**
- Modify: `src/systems/island_layer_shaders.cpp` (append new functions)
- Modify: `src/systems/island_simulator.h` (add function declarations)

### New shader functions to add:

**`buildOceanMidShaderBody()`** — thermohaline circulation
- Reads: terrain, ocean_surface (for SST-driven mixing), ocean_deep, own previous state
- Geostrophic velocity from T/S density gradient
- Temperature diffusion + vertical mixing with surface
- Salinity: evaporation from surface, freshwater runoff near coast
- Tick rate: every 5 ticks

**`buildOceanDeepShaderBody()`** — bottom currents + sediment
- Reads: terrain, ocean_mid, own previous state
- Bathymetry-following slow flow
- Sediment from bottom shear stress, deposition in low-velocity areas
- Temperature diffusion from mid
- Tick rate: every 10 ticks

**`buildAtmoMidShaderBody()`** — trade winds + clouds
- Reads: terrain, atmo_surface, atmo_upper (interpolated), ocean_surface
- Background easterly trade wind
- Moisture advection, condensation = clouds
- Orographic rain (windward/leeward)
- Tick rate: every 5 ticks

**`buildAtmoUpperShaderBody()`** — large-scale pressure
- Reads: atmo_mid, own previous state
- Slowly evolving pressure cells
- Seasonal variation via tick-based sinusoidal
- Tick rate: every 20 ticks

---

## Task 2: Update island_simulator.cpp — compile and dispatch new layers

**Files:**
- Modify: `src/systems/island_simulator.cpp`

### Changes:

1. **`compileLayer()` switch** — add cases for OceanMid, OceanDeep, AtmoMid, AtmoUpper
2. **`dispatchLayer()` texture bindings** — add binding blocks for each new layer's dependencies
3. **`dispatchCompute()` first-time setup** — compile all 6 layers (not just 2)
4. **Composite shader update** — add display mode branches for new layers in `buildCompositeShaderBody()`

---

## Task 3: Build, test, commit
