# Medieval Economy Phase 1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build the foundation of the medieval economy simulator — procedural England terrain, seasonal weather, settlement placement with road/river networks, and basic crop agriculture with food production flowing to settlements.

**Architecture:** `MedievalEconomy` class extends `DynamicSystem` with hybrid GPU+CPU. GPU compute shaders handle terrain generation, weather cycle, and crop growth on a 512x512 grid. CPU code manages a network of ~200 settlements with road connections, reads crop yields from GPU, and runs basic food production. Visualization via composite shader with data layer switching.

**Tech Stack:** C++20, OpenGL 4.3 compute shaders (GLSL 430, float only), ImGui, GLM

**Build command:** `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`

**Project root:** `C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer`

---

## File Structure

| File | Responsibility |
|------|---------------|
| `src/systems/medieval_economy.h` | Settlement struct, commodity enum, MedievalEconomy class declaration |
| `src/systems/medieval_economy.cpp` | Terrain dispatch, settlement placement, road generation, economic tick, UI |
| `src/systems/medieval_shaders.cpp` | GLSL shader sources: terrain gen, weather, agriculture, land use, composite display |
| `CMakeLists.txt` | Add new source files |
| `src/app.cpp` | Add MedievalEconomy to system list |
| `tests/CMakeLists.txt` | Add to test executables |

---

### Task 1: Create medieval_economy.h — types and class declaration

**Files:**
- Create: `src/systems/medieval_economy.h`

- [ ] **Step 1: Write the header**

Create `src/systems/medieval_economy.h` with:
- `NUM_COMMODITIES = 12` constant and commodity enum
- `Settlement` struct with all fields from spec (position, type, population, goods[12], prices[12], money, skills[4], culture, health, lord, taxRate, buildings[5], connections, roadQuality, port flags)
- `MedEconLayer` enum for GPU grid layers (Terrain, Weather, Agriculture, LandUse)
- `MedDisplayMode` enum for visualization modes
- `MedievalEconomy` class extending DynamicSystem with:
  - GPU: terrain/weather/agriculture/landuse textures (ping-pong), composite program
  - CPU: `std::vector<Settlement>` network, economic tick logic
  - Settlement placement and road generation methods
  - Preseed system
  - drawCustomUI, data layer selection

- [ ] **Step 2: No build yet (no .cpp files)**

---

### Task 2: Create medieval_shaders.cpp — GPU shader sources

**Files:**
- Create: `src/systems/medieval_shaders.cpp`

- [ ] **Step 1: Write terrain generation shader**

`buildMedTerrainShaderBody()`:
- Generate elongated England-like landmass (1.8:1 aspect ratio) using domain-warped noise
- Highland spine in upper 40% with Pennine-like ridge
- Lowland fertile south
- Soil fertility: gradient (south > north) + river valley bonus + noise
- Geology: ore deposits in highlands (iron=0.33, tin=0.66, coal=1.0)
- Initial forest from noise (denser at mid-elevation)
- Output: R=elevation, G=soil_fertility, B=geology, A=forest_density

`buildMedRiverShaderBody()`:
- Second pass: carve river channels by flowing downhill from highlands
- Mark river cells in a separate texture or by modifying terrain
- Actually simpler: embed river logic in terrain gen as a post-process

- [ ] **Step 2: Write weather shader**

`buildMedWeatherShaderBody()`:
- Seasonal temperature: `T = 10 + 8*sin(2π*day/365 - π/2) - elevation*0.005 - (1-uv.y)*4 + noise`
- Rainfall: westerly bias, orographic enhancement on western highlands, rain shadow east
- Snow: accumulates when T < 0, melts when T > 2
- Wind: seasonal westerly with noise
- Output: R=temperature, G=rainfall, B=snow_cover, A=wind

- [ ] **Step 3: Write agriculture shader**

`buildMedAgricultureShaderBody()`:
- Reads: terrain (soil), weather (temp, rain), land_use (what's planted), prev agriculture state
- Crop growth: `growth += dt * soil * temp_factor * rain_factor * (1 - frost)`
- temp_factor: bell curve centered at 18°C for wheat, 15°C for barley
- rain_factor: bell curve centered at 2mm/day
- Harvest: when growth >= 1.0, yield stored, growth resets
- Three-field rotation tracked via crop_type cycling
- Output: R=crop_type, G=growth_stage, B=yield, A=labour

- [ ] **Step 4: Write composite visualization shader**

`buildMedCompositeShaderBody()`:
- Mode 0: Terrain (green lowlands, brown highlands, blue rivers, white snow)
- Mode 1: Food production (green=surplus, red=deficit)
- Mode 2: Land use (gold=field, green=pasture, dark green=forest, brown=town, grey=road)
- Mode 3: Population (dot size heatmap)
- Mode 4: Weather (temperature as color)
- Settlement dots rendered from a uniform buffer of positions
- Roads as lines between settlement positions
- Rivers highlighted in blue

- [ ] **Step 5: Write shared preamble**

`buildMedShaderPreamble()`:
- Common uniforms: u_grid_res, u_terrain, u_tick, u_day_of_year
- Terrain sampling helpers
- Noise functions (hash, fbm — prefixed to avoid collisions)

---

### Task 3: Create medieval_economy.cpp — core implementation

**Files:**
- Create: `src/systems/medieval_economy.cpp`
- Modify: `CMakeLists.txt`
- Modify: `tests/CMakeLists.txt`

- [ ] **Step 1: Write constructor, texture management, parameter system**

Constructor initializes layers, allocates textures, builds params with tooltips.
Parameters: seed, highland_frac, river_count, fertility_grad, forest_init, ore_density, preseed_years, ticks_per_frame.

- [ ] **Step 2: Write settlement placement algorithm**

`void placeSettlements()`:
1. Read back terrain texture to CPU
2. Find coastline cells (elevation transitions)
3. Place ~15 ports at natural harbours
4. Place ~5 mines near ore deposits
5. Place ~20 market towns at fertile river crossings
6. Place ~3 cities at major positions
7. Fill ~150 villages in fertile areas
8. For each settlement: assign type, initial population, initial goods

- [ ] **Step 3: Write road/river network generation**

`void generateRoads()`:
1. For each settlement, find 2-4 nearest neighbours
2. Route roads along low-elevation paths (A* or greedy with slope cost)
3. Set road quality based on settlement types (village=0.2, market=0.5, city=0.8)
4. Mark river ports (settlements near river cells)
5. Store connections in Settlement::connections

- [ ] **Step 4: Write shader compilation and dispatch**

Follow IslandSimulator pattern:
- `compileTerrain()`, `compileWeather()`, `compileAgriculture()`, `compileComposite()`
- `dispatchTerrain()` — one-time generation
- `dispatchWeather()` — every tick
- `dispatchAgriculture()` — every 10 ticks
- `dispatchCompute()` — orchestrates everything + preseed + composite

- [ ] **Step 5: Write basic economic tick (CPU)**

`void economicTick()`:
- Read back agriculture texture around each settlement
- Sum crop yields for owned cells
- Store in settlement goods[0] (wheat) and goods[1] (barley)
- Basic consumption: `food_need = population * 0.1`
- Population grows if surplus, declines if deficit
- Run every tick after GPU dispatch

- [ ] **Step 6: Write custom UI**

`drawCustomUI()`:
- Display mode dropdown (Terrain, Food, Land Use, Population, Weather)
- Simulation controls (Play/Pause/Step, speed)
- Selected settlement info panel (click to select)
- Parameter sliders in collapsible section
- Settlement count and total population display

- [ ] **Step 7: Add to CMakeLists**

Add `src/systems/medieval_economy.cpp src/systems/medieval_shaders.cpp` to both the main executable and test executables.

- [ ] **Step 8: Build and verify**

---

### Task 4: Wire into App

**Files:**
- Modify: `src/app.cpp`

- [ ] **Step 1: Add include, create system, forward UI**

```cpp
#include "systems/medieval_economy.h"
```

In `App::init()`: add `m_systems.push_back(std::make_unique<MedievalEconomy>());`

In `drawSystemPanel()`: add dynamic_cast for MedievalEconomy custom UI forwarding.

- [ ] **Step 2: Build and verify**

- [ ] **Step 3: Commit**

---

### Task 5: Settlement visualization — render dots and roads on the composite

**Files:**
- Modify: `src/systems/medieval_economy.cpp` (upload settlement data to GPU)
- Modify: `src/systems/medieval_shaders.cpp` (render settlements in composite)

- [ ] **Step 1: Upload settlement positions as uniform array**

In dispatchCompute, before composite dispatch:
- Pack settlement positions + types + populations into a float array
- Upload as uniform buffer or SSBO
- Pass settlement count as uniform

- [ ] **Step 2: Render settlements as dots in composite shader**

In composite shader main():
- For each pixel, check distance to each settlement position
- If within radius (scaled by population): draw dot colored by type
- Between connected settlements: draw road line (thin brown)
- River cells: draw blue

- [ ] **Step 3: Build, verify dots appear on terrain**

- [ ] **Step 4: Commit**

---

### Task 6: Integration test

**Files:**
- Create: `tests/medieval_test.cpp`

- [ ] **Step 1: Write integration test**

Test that:
- Terrain generates with land and sea
- Weather produces reasonable temperature range (−5 to 25°C across year)
- Settlements are placed (count > 50)
- Roads connect settlements (each has >= 1 connection)
- After 365 ticks (1 year): crop yields are positive
- After 365 ticks: population is stable (not all dead)
- No NaN in any texture

- [ ] **Step 2: Add to CMakeLists, build, run**

- [ ] **Step 3: Commit all Phase 1**
