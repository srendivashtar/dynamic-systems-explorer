# Island Simulator Phase 1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build the foundation of the tropical island simulator — parametric terrain generation, ocean surface shallow-water solver, atmosphere surface wind/humidity, and wind-ocean coupling — as a new system within Dynamic Systems Explorer.

**Architecture:** A new `IslandSimulator` class owns a static terrain texture and a data-driven array of `SimulationLayer` structs with ping-pong textures. Phase 1 implements 2 active layers (ocean surface, atmosphere surface) plus terrain. All 12 texture pairs are allocated zero-filled for forward compatibility. Each layer's GLSL body is a separate raw string, concatenated with a shared preamble. The simulation clock advances layers in topologically-sorted dependency order.

**Tech Stack:** C++20, OpenGL 4.3 compute shaders (GLSL 430, float only), ImGui (docking + CollapsingHeader), GLM, GLFW

**Build command:** `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`

**Project root:** `C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer`

---

## File Structure

| File | Responsibility |
|------|---------------|
| `src/systems/island_simulator.h` | `LayerId` enum, `SimulationLayer` struct, `IslandSimulator` class declaration |
| `src/systems/island_simulator.cpp` | Constructor, terrain generation dispatch, simulation tick loop, layer dispatch, params, interaction, UI |
| `src/systems/island_layer_shaders.cpp` | Shared GLSL preamble builder + per-layer GLSL body strings (terrain, ocean_surface, atmo_surface for Phase 1) |
| `CMakeLists.txt` | Add new source files to executable |
| `tests/CMakeLists.txt` | Add new source files to diagnostic test |
| `src/app.cpp` | Add IslandSimulator to system list, forward custom UI |
| `src/app.h` | No changes needed (existing interface suffices) |

---

### Task 1: Create island_simulator.h — types and class declaration

**Files:**
- Create: `src/systems/island_simulator.h`

- [ ] **Step 1: Write the header**

Create `src/systems/island_simulator.h`:

```cpp
#pragma once
#include "system.h"
#include "../render/colormap.h"
#include <glad/gl.h>
#include <imgui.h>
#include <string>
#include <vector>
#include <array>

// ── Layer IDs ──────────────────────────────────────────────────

enum class LayerId : int {
    OceanSurface = 0,
    OceanMid,
    OceanDeep,
    AtmoSurface,
    AtmoMid,
    AtmoUpper,
    Soil,
    Flora,
    Fauna,
    Reef,
    Pelagic,
    COUNT
};

static constexpr int NUM_LAYERS = (int)LayerId::COUNT;

// ── Display mode (terrain + layers) ───────────────────────────

enum class DisplayMode : int {
    Terrain = 0,
    OceanSurface,
    OceanMid,
    OceanDeep,
    AtmoSurface,
    AtmoMid,
    AtmoUpper,
    Soil,
    Flora,
    Fauna,
    Reef,
    Pelagic,
    COUNT
};

static const char* DISPLAY_MODE_NAMES[] = {
    "Terrain",
    "Ocean Surface", "Ocean Mid", "Ocean Deep",
    "Atmo Surface", "Atmo Mid", "Atmo Upper",
    "Soil", "Flora", "Fauna",
    "Reef Ecosystem", "Pelagic Life"
};

// ── Simulation Layer ──────────────────────────────────────────

struct SimulationLayer {
    LayerId id;
    const char* name;
    int tick_interval;
    std::vector<LayerId> reads;
    GLuint program = 0;
    GLuint tex[2] = {0, 0};
    int current = 0;
    int default_colormap;
    bool active = false;  // false until shader is compiled

    GLuint readTex()  const { return tex[current]; }
    GLuint writeTex() const { return tex[1 - current]; }
    void swap() { current = 1 - current; }
};

// ── Island Simulator ──────────────────────────────────────────

class IslandSimulator : public DynamicSystem {
public:
    IslandSimulator();
    ~IslandSimulator();

    const char* name() const override { return "Island Simulator"; }
    std::vector<ParamDescriptor>& params() override { return m_params; }
    void setParam(const std::string& name, double value) override;
    void step(double dt) override;
    void reset() override;

    bool usesGpu() const override { return true; }
    unsigned int getTexture() const override { return m_displayTex; }
    void dispatchCompute(int w, int h) override;

    void onScroll(double xoff, double yoff, bool ctrl, bool shift, bool alt) override;
    void onDrag(double dx, double dy) override;

    void drawCustomUI();

private:
    // Terrain
    GLuint m_terrainTex = 0;
    int m_gridRes = 512;
    GLuint m_terrainProgram = 0;
    bool m_terrainDirty = true;

    // Terrain parameters
    int m_seed = 42;
    float m_islandRadius = 0.4f;
    int m_peakCount = 2;
    float m_peakHeight = 800.0f;
    float m_reefWidth = 0.1f;
    float m_bayDepth = 0.2f;

    // Layers
    std::array<SimulationLayer, NUM_LAYERS> m_layers;
    void initLayers();
    void allocateTextures();
    void freeTextures();

    // Simulation state
    int m_tick = 0;
    bool m_playing = false;
    int m_ticksPerFrame = 1;
    float m_physDt = 60.0f; // seconds per tick

    // Display
    DisplayMode m_displayMode = DisplayMode::Terrain;
    GLuint m_displayTex = 0;  // the texture getTexture() returns
    ColormapManager m_colormap;
    bool m_colormapReady = false;
    bool m_showContours = false;
    bool m_showCoastline = true;
    double m_centerX = 0.5, m_centerY = 0.5;
    double m_zoom = 1.0;
    int m_viewW = 0, m_viewH = 0;

    // Params (sliders)
    std::vector<ParamDescriptor> m_params;
    void rebuildParams();

    // Shader management
    void compileTerrain();
    void compileLayer(LayerId id);
    void dispatchTerrain();
    void dispatchLayer(SimulationLayer& layer);
    std::string m_lastError;

    // Display compositing
    GLuint m_compositeProgram = 0;
    void compileComposite();
    void compositeDisplay(int w, int h);
};

// ── Shader source builders (implemented in island_layer_shaders.cpp) ──

std::string buildIslandShaderPreamble(int gridRes);
std::string buildTerrainShaderBody();
std::string buildOceanSurfaceShaderBody();
std::string buildAtmoSurfaceShaderBody();
std::string buildCompositeShaderBody();
```

- [ ] **Step 2: Verify syntax (will compile in Task 3)**

No build yet — the .cpp files don't exist.

---

### Task 2: Create island_layer_shaders.cpp — GLSL shader sources

**Files:**
- Create: `src/systems/island_layer_shaders.cpp`

- [ ] **Step 1: Write the shared preamble builder**

Create `src/systems/island_layer_shaders.cpp`:

```cpp
#include "island_simulator.h"
#include <sstream>

// ── Shared preamble for all island compute shaders ────────────

std::string buildIslandShaderPreamble(int gridRes) {
    std::ostringstream s;
    s << "#version 430\n\n";
    s << "layout(local_size_x = 16, local_size_y = 16) in;\n";
    s << "layout(rgba32f, binding = 0) uniform image2D outTex;\n\n";
    s << "uniform int u_grid_res;\n";
    s << "uniform sampler2D u_terrain;\n\n";
    s << R"(
// Sample terrain at normalized coords
vec4 sampleTerrain(vec2 uv) {
    return texture(u_terrain, uv);
}

// Get elevation at grid position (negative = underwater)
float elevation(ivec2 px) {
    vec2 uv = (vec2(px) + 0.5) / vec2(u_grid_res);
    return sampleTerrain(uv).r;
}

// Check if cell is ocean
bool isOcean(ivec2 px) {
    return elevation(px) < 0.0;
}

// Check if cell is land
bool isLand(ivec2 px) {
    return elevation(px) >= 0.0;
}

float slope(ivec2 px) {
    vec2 uv = (vec2(px) + 0.5) / vec2(u_grid_res);
    return sampleTerrain(uv).b;
}

float distToCoast(ivec2 px) {
    vec2 uv = (vec2(px) + 0.5) / vec2(u_grid_res);
    return sampleTerrain(uv).a;
}

// Domain size in meters (20km x 20km)
const float DOMAIN_SIZE = 20000.0;

float cellSize() {
    return DOMAIN_SIZE / float(u_grid_res);
}

)";
    return s.str();
}
```

- [ ] **Step 2: Write the terrain generation shader body**

Append to `src/systems/island_layer_shaders.cpp`:

```cpp
// ── Terrain generation shader ─────────────────────────────────

std::string buildTerrainShaderBody() {
    return R"(
uniform int u_seed;
uniform float u_island_radius;
uniform int u_peak_count;
uniform float u_peak_height;
uniform float u_reef_width;
uniform float u_bay_depth;

// Simple hash-based noise (no external dependencies)
float hash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f); // smoothstep
    float a = hash(i);
    float b = hash(i + vec2(1.0, 0.0));
    float c = hash(i + vec2(0.0, 1.0));
    float d = hash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm(vec2 p, int octaves) {
    float value = 0.0;
    float amplitude = 0.5;
    float frequency = 1.0;
    for (int i = 0; i < octaves; i++) {
        value += amplitude * noise(p * frequency);
        frequency *= 2.0;
        amplitude *= 0.5;
    }
    return value;
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    vec2 center = vec2(0.5);
    float dist = length(uv - center);

    // Radial falloff for island shape
    float falloff = smoothstep(u_island_radius, u_island_radius * 0.3, dist);

    // Bay carving
    float bayNoise = fbm(uv * 3.0 + vec2(float(u_seed) * 0.1, 0.0), 3);
    falloff *= mix(1.0, bayNoise, u_bay_depth);

    // Place peaks
    float peakContrib = 0.0;
    for (int i = 0; i < u_peak_count; i++) {
        // Deterministic peak positions from seed
        float px_f = hash(vec2(float(u_seed + i * 137), 0.5));
        float py_f = hash(vec2(0.5, float(u_seed + i * 251)));
        vec2 peakPos = center + (vec2(px_f, py_f) - 0.5) * u_island_radius * 0.6;
        float d = length(uv - peakPos);
        peakContrib += exp(-d * d / (u_island_radius * u_island_radius * 0.02));
    }
    peakContrib = min(peakContrib, 1.0);

    // Terrain noise
    float terrainNoise = fbm(uv * 8.0 + float(u_seed) * 0.37, 4) * 0.3;

    // Combine: elevation in meters
    float elev = (falloff * (peakContrib * u_peak_height + terrainNoise * 200.0)) - 50.0;

    // Reef shelf: shallow ring around island
    float shelfDist = abs(dist - u_island_radius) / max(u_reef_width, 0.001);
    if (dist > u_island_radius * 0.8 && dist < u_island_radius + u_reef_width && elev < 0.0) {
        float shelfHeight = -5.0 * smoothstep(0.0, 1.0, shelfDist); // shallow: -5m
        elev = max(elev, shelfHeight);
    }

    // Deep ocean far from island
    if (dist > u_island_radius + u_reef_width * 2.0) {
        float deepFactor = smoothstep(u_island_radius + u_reef_width * 2.0, 1.0, dist);
        elev = min(elev, mix(elev, -4000.0, deepFactor));
    }

    // Compute slope via central differences (approximate — recomputed in a second pass ideally,
    // but for Phase 1 we use neighbor noise evaluation)
    vec2 dx = vec2(1.0 / float(u_grid_res), 0.0);
    vec2 dy = vec2(0.0, 1.0 / float(u_grid_res));
    float hL = fbm((uv - dx) * 8.0 + float(u_seed) * 0.37, 4) * 0.3;
    float hR = fbm((uv + dx) * 8.0 + float(u_seed) * 0.37, 4) * 0.3;
    float hD = fbm((uv - dy) * 8.0 + float(u_seed) * 0.37, 4) * 0.3;
    float hU = fbm((uv + dy) * 8.0 + float(u_seed) * 0.37, 4) * 0.3;
    float slopeVal = length(vec2(hR - hL, hU - hD)) * float(u_grid_res) * 0.5;

    // Distance to coast: approximate as distance to elevation=0 contour
    // For Phase 1, use a simple approximation based on elevation gradient
    float coastDist = abs(elev) / max(slopeVal * DOMAIN_SIZE + 1.0, 1.0);
    coastDist = clamp(coastDist / (DOMAIN_SIZE * 0.1), 0.0, 1.0);

    // Soil type: based on elevation + noise
    float soilType = clamp((elev / u_peak_height) + terrainNoise * 0.3, 0.0, 1.0);

    imageStore(outTex, px, vec4(elev, soilType, slopeVal, coastDist));
}
)";
}
```

- [ ] **Step 3: Write the ocean surface shader body**

Append to `src/systems/island_layer_shaders.cpp`:

```cpp
// ── Ocean surface shader ──────────────────────────────────────

std::string buildOceanSurfaceShaderBody() {
    return R"(
uniform sampler2D u_ocean_prev;   // previous ocean surface state
uniform sampler2D u_atmo_surface; // atmosphere surface (wind)
uniform float u_dt;               // physical timestep in seconds
uniform int u_tick;

const float GRAVITY = 9.81;
const float FRICTION = 0.001;
const float CORIOLIS = 0.00005; // approximate for tropics (~15 deg latitude)
const float WIND_DRAG = 0.001;

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);

    // Land cells: write zeros
    if (elev >= 0.0) {
        imageStore(outTex, px, vec4(0.0));
        return;
    }

    float depth = -elev; // positive depth in meters
    float dx = cellSize();

    // Read previous state
    vec4 prev = texture(u_ocean_prev, uv);
    float u = prev.r;  // velocity x
    float v = prev.g;  // velocity y
    float h = prev.b;  // wave height perturbation
    float sst = prev.a; // sea surface temperature

    // Initialize SST on first tick
    if (u_tick == 0) {
        sst = 28.0; // tropical baseline SST in Celsius
    }

    // Read neighbor heights for pressure gradient
    vec2 texel = vec2(1.0 / float(u_grid_res));
    float hL = texture(u_ocean_prev, uv - vec2(texel.x, 0)).b;
    float hR = texture(u_ocean_prev, uv + vec2(texel.x, 0)).b;
    float hD = texture(u_ocean_prev, uv - vec2(0, texel.y)).b;
    float hU = texture(u_ocean_prev, uv + vec2(0, texel.y)).b;

    // Mask out land neighbors
    float eL = elevation(px + ivec2(-1, 0));
    float eR = elevation(px + ivec2( 1, 0));
    float eD = elevation(px + ivec2( 0,-1));
    float eU = elevation(px + ivec2( 0, 1));
    if (eL >= 0.0) hL = h;
    if (eR >= 0.0) hR = h;
    if (eD >= 0.0) hD = h;
    if (eU >= 0.0) hU = h;

    // Pressure gradient (implicit-like: damped)
    float dhdx = (hR - hL) / (2.0 * dx);
    float dhdy = (hU - hD) / (2.0 * dx);

    // Wind stress from atmosphere
    vec4 atmo = texture(u_atmo_surface, uv);
    float windU = atmo.r;
    float windV = atmo.g;
    float windSpeed = length(vec2(windU, windV));
    float stressU = WIND_DRAG * windU * windSpeed / max(depth, 1.0);
    float stressV = WIND_DRAG * windV * windSpeed / max(depth, 1.0);

    // Semi-implicit momentum update
    float du = (-GRAVITY * dhdx + stressU - FRICTION * u + CORIOLIS * v) * u_dt;
    float dv = (-GRAVITY * dhdy + stressV - FRICTION * v - CORIOLIS * u) * u_dt;

    // Damping for stability
    float damping = 1.0 / (1.0 + FRICTION * u_dt);
    u = (u + du) * damping;
    v = (v + dv) * damping;

    // Clamp velocities for stability
    float maxVel = dx / u_dt; // CFL limit
    u = clamp(u, -maxVel, maxVel);
    v = clamp(v, -maxVel, maxVel);

    // Continuity: wave height update
    float uL = texture(u_ocean_prev, uv - vec2(texel.x, 0)).r;
    float uR = texture(u_ocean_prev, uv + vec2(texel.x, 0)).r;
    float vD = texture(u_ocean_prev, uv - vec2(0, texel.y)).g;
    float vU = texture(u_ocean_prev, uv + vec2(0, texel.y)).g;
    // Mask land
    if (eL >= 0.0) uL = 0.0;
    if (eR >= 0.0) uR = 0.0;
    if (eD >= 0.0) vD = 0.0;
    if (eU >= 0.0) vU = 0.0;

    float divergence = ((uR - uL) + (vU - vD)) / (2.0 * dx);
    h -= depth * divergence * u_dt;

    // Damp wave height
    h *= 0.999;

    // SST evolution: solar heating + evaporative cooling
    float solarHeating = 0.001; // degrees per second (simplified)
    float evapCooling = 0.0005 * windSpeed;
    sst += (solarHeating - evapCooling) * u_dt;
    sst = clamp(sst, 15.0, 35.0);

    imageStore(outTex, px, vec4(u, v, h, sst));
}
)";
}
```

- [ ] **Step 4: Write the atmosphere surface shader body**

Append to `src/systems/island_layer_shaders.cpp`:

```cpp
// ── Atmosphere surface shader ─────────────────────────────────

std::string buildAtmoSurfaceShaderBody() {
    return R"(
uniform sampler2D u_atmo_prev;    // previous atmosphere state
uniform sampler2D u_ocean_surface; // ocean surface (for SST -> evaporation)
uniform float u_dt;
uniform int u_tick;

const float PRESSURE_SPEED = 50.0;  // pressure wave propagation (m/s, damped)
const float FRICTION = 0.005;
const float CORIOLIS = 0.00005;
const float EVAP_RATE = 0.00001;    // humidity gain from ocean per second
const float PRECIP_THRESHOLD = 0.8; // humidity level that triggers rain

// Background trade wind (easterly)
const vec2 TRADE_WIND = vec2(-3.0, 0.5); // m/s, east-to-west with slight north component

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);
    float dx = cellSize();

    // Read previous state
    vec4 prev = texture(u_atmo_prev, uv);
    float windU = prev.r;
    float windV = prev.g;
    float humidity = prev.b;
    float pressure = prev.a;

    // Initialize on first tick
    if (u_tick == 0) {
        windU = TRADE_WIND.x;
        windV = TRADE_WIND.y;
        humidity = 0.5;
        pressure = 1013.0; // hPa
    }

    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Pressure gradient
    float pL = texture(u_atmo_prev, uv - vec2(texel.x, 0)).a;
    float pR = texture(u_atmo_prev, uv + vec2(texel.x, 0)).a;
    float pD = texture(u_atmo_prev, uv - vec2(0, texel.y)).a;
    float pU = texture(u_atmo_prev, uv + vec2(0, texel.y)).a;

    float dpdx = (pR - pL) / (2.0 * dx);
    float dpdy = (pU - pD) / (2.0 * dx);

    // Wind from pressure gradient + Coriolis + trade wind relaxation + friction
    float du = (-dpdx * PRESSURE_SPEED + CORIOLIS * windV - FRICTION * (windU - TRADE_WIND.x)) * u_dt;
    float dv = (-dpdy * PRESSURE_SPEED - CORIOLIS * windU - FRICTION * (windV - TRADE_WIND.y)) * u_dt;

    windU += du;
    windV += dv;

    // Orographic forcing: terrain deflection
    if (elev > 0.0) {
        // Wind slows down over terrain, pushed upward (increases humidity condensation)
        float terrainFactor = clamp(elev / 500.0, 0.0, 1.0);
        windU *= (1.0 - 0.3 * terrainFactor);
        windV *= (1.0 - 0.3 * terrainFactor);

        // Orographic lift -> precipitation
        float windSpeed = length(vec2(windU, windV));
        float slopeVal = slope(px);
        float liftFactor = slopeVal * windSpeed * 0.01;
        humidity -= liftFactor * u_dt; // moisture drops out as rain
    }

    // Evaporation from ocean
    if (elev < 0.0) {
        vec4 ocean = texture(u_ocean_surface, uv);
        float sst = ocean.a;
        float windSpeed = length(vec2(windU, windV));
        float evap = EVAP_RATE * sst * windSpeed;
        humidity += evap * u_dt;
    }

    // Precipitation: humidity above threshold falls as rain
    if (humidity > PRECIP_THRESHOLD) {
        float excess = humidity - PRECIP_THRESHOLD;
        humidity -= excess * 0.1 * u_dt; // gradual rainfall
    }

    humidity = clamp(humidity, 0.0, 1.0);

    // Pressure update from convergence/divergence
    float uL = texture(u_atmo_prev, uv - vec2(texel.x, 0)).r;
    float uR = texture(u_atmo_prev, uv + vec2(texel.x, 0)).r;
    float vD = texture(u_atmo_prev, uv - vec2(0, texel.y)).g;
    float vU = texture(u_atmo_prev, uv + vec2(0, texel.y)).g;
    float divergence = ((uR - uL) + (vU - vD)) / (2.0 * dx);
    pressure -= PRESSURE_SPEED * divergence * u_dt;

    // Relax pressure toward baseline
    pressure = mix(pressure, 1013.0, 0.001 * u_dt);

    imageStore(outTex, px, vec4(windU, windV, humidity, pressure));
}
)";
}
```

- [ ] **Step 5: Write the composite display shader body**

Append to `src/systems/island_layer_shaders.cpp`:

```cpp
// ── Composite display shader ──────────────────────────────────
// Reads one layer texture + terrain + colormap, writes display texture

std::string buildCompositeShaderBody() {
    return R"(
uniform sampler2D u_layer;      // the layer to display
uniform int u_display_mode;     // 0=terrain, 1+=layers
uniform sampler1D u_colormap;
uniform int u_show_coastline;
uniform ivec2 u_resolution;
uniform vec2 u_center;
uniform float u_zoom;

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_resolution.x || px.y >= u_resolution.y) return;

    // Map viewport pixel to grid UV
    float aspect = float(u_resolution.x) / float(u_resolution.y);
    vec2 uv;
    uv.x = u_center.x + (float(px.x) / float(u_resolution.x) - 0.5) / u_zoom * aspect;
    uv.y = u_center.y + (float(px.y) / float(u_resolution.y) - 0.5) / u_zoom;

    // Out of bounds: dark
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        imageStore(outTex, px, vec4(0.05, 0.05, 0.08, 1.0));
        return;
    }

    vec4 terrain = texture(u_terrain, uv);
    float elev = terrain.r;
    vec4 color;

    if (u_display_mode == 0) {
        // Terrain visualization
        if (elev < -100.0) {
            color = vec4(0.02, 0.05, 0.2, 1.0);  // deep ocean
        } else if (elev < -5.0) {
            float t = clamp((elev + 100.0) / 95.0, 0.0, 1.0);
            color = mix(vec4(0.02, 0.05, 0.2, 1.0), vec4(0.1, 0.3, 0.6, 1.0), t); // shallow ocean
        } else if (elev < 0.0) {
            color = vec4(0.15, 0.5, 0.7, 1.0); // reef shelf
        } else if (elev < 50.0) {
            color = vec4(0.76, 0.7, 0.5, 1.0); // beach
        } else if (elev < 400.0) {
            float t = clamp((elev - 50.0) / 350.0, 0.0, 1.0);
            color = mix(vec4(0.2, 0.6, 0.15, 1.0), vec4(0.1, 0.4, 0.08, 1.0), t); // vegetation
        } else {
            float t = clamp((elev - 400.0) / 600.0, 0.0, 1.0);
            color = mix(vec4(0.4, 0.35, 0.25, 1.0), vec4(0.95, 0.95, 0.97, 1.0), t); // rock to snow
        }
    } else {
        // Layer visualization via colormap
        vec4 layerData = texture(u_layer, uv);
        float value;

        if (u_display_mode == 1) {
            // Ocean surface: show current speed
            value = clamp(length(layerData.rg) / 3.0, 0.0, 1.0);
        } else if (u_display_mode == 4) {
            // Atmo surface: show wind speed
            value = clamp(length(layerData.rg) / 10.0, 0.0, 1.0);
        } else {
            // Default: channel 0 normalized
            value = clamp(layerData.r * 0.5 + 0.5, 0.0, 1.0);
        }

        color = texture(u_colormap, value);
    }

    // Coastline overlay
    if (u_show_coastline == 1) {
        float coast = terrain.a; // distance to coast
        if (coast < 0.02) {
            color = mix(color, vec4(1.0, 1.0, 1.0, 1.0), 0.5 * smoothstep(0.02, 0.0, coast));
        }
    }

    imageStore(outTex, px, color);
}
)";
}
```

- [ ] **Step 6: Build (will fail — no island_simulator.cpp yet, just verifying shader file compiles)**

This file will be compiled along with island_simulator.cpp in Task 3.

---

### Task 3: Create island_simulator.cpp — core implementation

**Files:**
- Create: `src/systems/island_simulator.cpp`
- Modify: `CMakeLists.txt`
- Modify: `tests/CMakeLists.txt`

- [ ] **Step 1: Write island_simulator.cpp**

Create `src/systems/island_simulator.cpp`:

```cpp
#include "island_simulator.h"
#include <imgui.h>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <cmath>

// ── Layer definitions (data-driven) ───────────────────────────

static SimulationLayer makeLayer(LayerId id, const char* name, int interval,
                                  std::vector<LayerId> reads, int colormap) {
    SimulationLayer l;
    l.id = id;
    l.name = name;
    l.tick_interval = interval;
    l.reads = std::move(reads);
    l.default_colormap = colormap;
    l.active = false;
    return l;
}

// ── Constructor / Destructor ──────────────────────────────────

IslandSimulator::IslandSimulator() {
    initLayers();
    rebuildParams();
}

IslandSimulator::~IslandSimulator() {
    freeTextures();
    if (m_terrainTex) glDeleteTextures(1, &m_terrainTex);
    if (m_terrainProgram) glDeleteProgram(m_terrainProgram);
    if (m_compositeProgram) glDeleteProgram(m_compositeProgram);
    if (m_displayTex) glDeleteTextures(1, &m_displayTex);
    for (auto& l : m_layers) {
        if (l.program) glDeleteProgram(l.program);
    }
}

void IslandSimulator::initLayers() {
    // Colormap indices: 5=Ocean, 3=Viridis, 6=Fire, 13=Green-White-Purple, 2=Inferno, 12=Blue-White-Red, 10=Neon
    m_layers[0]  = makeLayer(LayerId::OceanSurface, "Ocean Surface", 1,
                             {LayerId::AtmoSurface}, 5);
    m_layers[1]  = makeLayer(LayerId::OceanMid, "Ocean Mid", 5,
                             {LayerId::OceanSurface, LayerId::OceanDeep}, 5);
    m_layers[2]  = makeLayer(LayerId::OceanDeep, "Ocean Deep", 10,
                             {LayerId::OceanMid}, 5);
    m_layers[3]  = makeLayer(LayerId::AtmoSurface, "Atmo Surface", 1,
                             {LayerId::OceanSurface}, 3);
    m_layers[4]  = makeLayer(LayerId::AtmoMid, "Atmo Mid", 5,
                             {LayerId::AtmoSurface, LayerId::AtmoUpper, LayerId::OceanSurface}, 3);
    m_layers[5]  = makeLayer(LayerId::AtmoUpper, "Atmo Upper", 20,
                             {LayerId::AtmoMid}, 3);
    m_layers[6]  = makeLayer(LayerId::Soil, "Soil", 10,
                             {LayerId::AtmoSurface}, 6);
    m_layers[7]  = makeLayer(LayerId::Flora, "Flora", 20,
                             {LayerId::Soil, LayerId::AtmoSurface}, 13);
    m_layers[8]  = makeLayer(LayerId::Fauna, "Fauna", 50,
                             {LayerId::Flora, LayerId::Soil}, 2);
    m_layers[9]  = makeLayer(LayerId::Reef, "Reef", 20,
                             {LayerId::OceanSurface, LayerId::OceanMid}, 12);
    m_layers[10] = makeLayer(LayerId::Pelagic, "Pelagic", 100,
                             {LayerId::OceanSurface, LayerId::OceanMid, LayerId::Reef}, 10);
}

// ── Texture management ────────────────────────────────────────

void IslandSimulator::allocateTextures() {
    freeTextures();

    // Terrain texture
    if (!m_terrainTex) {
        glGenTextures(1, &m_terrainTex);
        glBindTexture(GL_TEXTURE_2D, m_terrainTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, m_gridRes, m_gridRes, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    // All layer textures (zero-filled)
    std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);
    for (auto& l : m_layers) {
        for (int i = 0; i < 2; i++) {
            if (!l.tex[i]) {
                glGenTextures(1, &l.tex[i]);
            }
            glBindTexture(GL_TEXTURE_2D, l.tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, m_gridRes, m_gridRes, 0,
                         GL_RGBA, GL_FLOAT, zeros.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    }
}

void IslandSimulator::freeTextures() {
    for (auto& l : m_layers) {
        for (int i = 0; i < 2; i++) {
            if (l.tex[i]) { glDeleteTextures(1, &l.tex[i]); l.tex[i] = 0; }
        }
    }
}

// ── Parameters ────────────────────────────────────────────────

void IslandSimulator::rebuildParams() {
    m_params.clear();
    m_params.push_back({"seed", 0, 99999, 42, (double)m_seed,
        "Random seed for terrain generation. Different seeds produce different islands."});
    m_params.push_back({"island_radius", 0.1, 1.0, 0.4, (double)m_islandRadius,
        "Size of the island relative to the grid. Larger values create bigger islands."});
    m_params.push_back({"peak_count", 1, 5, 2, (double)m_peakCount,
        "Number of volcanic peaks. More peaks create mountain ranges."});
    m_params.push_back({"peak_height", 100, 3000, 800, (double)m_peakHeight,
        "Maximum elevation in meters. Higher peaks create stronger orographic effects."});
    m_params.push_back({"reef_width", 0.0, 0.3, 0.1, (double)m_reefWidth,
        "Width of the shallow reef shelf around the island."});
    m_params.push_back({"bay_depth", 0.0, 0.5, 0.2, (double)m_bayDepth,
        "How deeply bays indent the coastline. Higher values create more irregular coasts."});
    m_params.push_back({"ticks_per_frame", 1, 100, 1, (double)m_ticksPerFrame,
        "Simulation speed. Each tick = 60 seconds of simulated time."});
}

void IslandSimulator::setParam(const std::string& name, double value) {
    for (auto& p : m_params) {
        if (p.name == name) { p.value = value; break; }
    }
    if (name == "seed") { m_seed = (int)value; m_terrainDirty = true; }
    else if (name == "island_radius") { m_islandRadius = (float)value; m_terrainDirty = true; }
    else if (name == "peak_count") { m_peakCount = (int)value; m_terrainDirty = true; }
    else if (name == "peak_height") { m_peakHeight = (float)value; m_terrainDirty = true; }
    else if (name == "reef_width") { m_reefWidth = (float)value; m_terrainDirty = true; }
    else if (name == "bay_depth") { m_bayDepth = (float)value; m_terrainDirty = true; }
    else if (name == "ticks_per_frame") { m_ticksPerFrame = (int)value; }
}

void IslandSimulator::reset() {
    m_tick = 0;
    m_playing = false;
    m_terrainDirty = true;
    m_lastError.clear();
    // Re-zero all layer textures
    if (m_layers[0].tex[0]) {
        std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);
        for (auto& l : m_layers) {
            for (int i = 0; i < 2; i++) {
                glBindTexture(GL_TEXTURE_2D, l.tex[i]);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_gridRes, m_gridRes,
                                GL_RGBA, GL_FLOAT, zeros.data());
            }
        }
    }
}

// ── step() — called by App when playing ───────────────────────

void IslandSimulator::step(double) {
    // Not used — simulation runs in dispatchCompute
}

// ── Shader compilation ────────────────────────────────────────

static GLuint compileComputeShader(const std::string& src, std::string& error) {
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    const char* c = src.c_str();
    glShaderSource(shader, 1, &c, nullptr);
    glCompileShader(shader);

    int ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetShaderInfoLog(shader, sizeof(buf), nullptr, buf);
        error = std::string("Compile: ") + buf;
        std::cerr << "[IslandSimulator] GLSL error:\n" << buf << "\n--- Source ---\n" << src << "\n";
        glDeleteShader(shader);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, shader);
    glLinkProgram(prog);
    glDeleteShader(shader);

    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetProgramInfoLog(prog, sizeof(buf), nullptr, buf);
        error = std::string("Link: ") + buf;
        std::cerr << "[IslandSimulator] Link error:\n" << buf << "\n";
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

void IslandSimulator::compileTerrain() {
    if (m_terrainProgram) { glDeleteProgram(m_terrainProgram); m_terrainProgram = 0; }
    std::string src = buildIslandShaderPreamble(m_gridRes) + buildTerrainShaderBody();
    m_terrainProgram = compileComputeShader(src, m_lastError);
}

void IslandSimulator::compileLayer(LayerId id) {
    auto& layer = m_layers[(int)id];
    if (layer.program) { glDeleteProgram(layer.program); layer.program = 0; }

    std::string body;
    switch (id) {
        case LayerId::OceanSurface: body = buildOceanSurfaceShaderBody(); break;
        case LayerId::AtmoSurface:  body = buildAtmoSurfaceShaderBody(); break;
        default: return; // Not implemented yet (Phase 2+)
    }

    std::string src = buildIslandShaderPreamble(m_gridRes) + body;
    layer.program = compileComputeShader(src, m_lastError);
    layer.active = (layer.program != 0);
}

void IslandSimulator::compileComposite() {
    if (m_compositeProgram) { glDeleteProgram(m_compositeProgram); m_compositeProgram = 0; }
    std::string src = buildIslandShaderPreamble(m_gridRes) + buildCompositeShaderBody();
    m_compositeProgram = compileComputeShader(src, m_lastError);
}

// ── Terrain dispatch ──────────────────────────────────────────

void IslandSimulator::dispatchTerrain() {
    if (!m_terrainProgram) return;
    glUseProgram(m_terrainProgram);
    glBindImageTexture(0, m_terrainTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_grid_res"), m_gridRes);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_seed"), m_seed);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_island_radius"), m_islandRadius);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_peak_count"), m_peakCount);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_peak_height"), m_peakHeight);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_reef_width"), m_reefWidth);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_bay_depth"), m_bayDepth);
    glDispatchCompute((m_gridRes + 15) / 16, (m_gridRes + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
}

// ── Layer dispatch ────────────────────────────────────────────

void IslandSimulator::dispatchLayer(SimulationLayer& layer) {
    if (!layer.active || !layer.program) return;

    glUseProgram(layer.program);
    glBindImageTexture(0, layer.writeTex(), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);

    // Bind terrain at unit 1
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_terrainTex);
    glUniform1i(glGetUniformLocation(layer.program, "u_terrain"), 1);
    glUniform1i(glGetUniformLocation(layer.program, "u_grid_res"), m_gridRes);

    // Bind layer-specific textures
    int texUnit = 2;
    if (layer.id == LayerId::OceanSurface) {
        // Previous ocean state
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_prev"), texUnit++);
        // Atmosphere surface
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::AtmoSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_surface"), texUnit++);
    } else if (layer.id == LayerId::AtmoSurface) {
        // Previous atmo state
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_prev"), texUnit++);
        // Ocean surface
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_surface"), texUnit++);
    }

    glUniform1f(glGetUniformLocation(layer.program, "u_dt"), m_physDt);
    glUniform1i(glGetUniformLocation(layer.program, "u_tick"), m_tick);

    glDispatchCompute((m_gridRes + 15) / 16, (m_gridRes + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);

    layer.swap();
}

// ── Display compositing ───────────────────────────────────────

void IslandSimulator::compositeDisplay(int w, int h) {
    if (!m_compositeProgram) return;

    // Ensure display texture
    if (m_viewW != w || m_viewH != h || !m_displayTex) {
        if (m_displayTex) glDeleteTextures(1, &m_displayTex);
        glGenTextures(1, &m_displayTex);
        glBindTexture(GL_TEXTURE_2D, m_displayTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_viewW = w; m_viewH = h;
    }

    glUseProgram(m_compositeProgram);
    glBindImageTexture(0, m_displayTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);

    // Terrain
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_terrainTex);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_terrain"), 1);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_grid_res"), m_gridRes);

    // Layer texture
    int modeInt = (int)m_displayMode;
    GLuint layerTex = 0;
    if (modeInt > 0 && modeInt <= NUM_LAYERS) {
        layerTex = m_layers[modeInt - 1].readTex();
    }
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, layerTex ? layerTex : m_terrainTex);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_layer"), 2);

    // Colormap
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_1D, m_colormap.texture());
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_colormap"), 3);

    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_display_mode"), modeInt);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_show_coastline"), m_showCoastline ? 1 : 0);
    glUniform2i(glGetUniformLocation(m_compositeProgram, "u_resolution"), w, h);
    glUniform2f(glGetUniformLocation(m_compositeProgram, "u_center"), (float)m_centerX, (float)m_centerY);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_zoom"), (float)m_zoom);

    glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    glActiveTexture(GL_TEXTURE0);
}

// ── Main dispatch (called every frame) ────────────────────────

void IslandSimulator::dispatchCompute(int w, int h) {
    if (!m_colormapReady) {
        m_colormap.init();
        m_colormapReady = true;
    }

    // First-time setup
    if (!m_terrainTex) {
        allocateTextures();
        compileTerrain();
        compileLayer(LayerId::OceanSurface);
        compileLayer(LayerId::AtmoSurface);
        compileComposite();
    }

    // Regenerate terrain if dirty
    if (m_terrainDirty && m_terrainProgram) {
        dispatchTerrain();
        m_terrainDirty = false;
        m_tick = 0;
        // Re-zero layers
        std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);
        for (auto& l : m_layers) {
            for (int i = 0; i < 2; i++) {
                glBindTexture(GL_TEXTURE_2D, l.tex[i]);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_gridRes, m_gridRes,
                                GL_RGBA, GL_FLOAT, zeros.data());
            }
        }
    }

    // Advance simulation
    if (m_playing) {
        for (int t = 0; t < m_ticksPerFrame; t++) {
            // Update order: atmo first (so ocean reads fresh wind), then ocean
            // Phase 1: only OceanSurface and AtmoSurface are active
            for (auto& layer : m_layers) {
                if (layer.active && (m_tick % layer.tick_interval == 0)) {
                    dispatchLayer(layer);
                }
            }
            m_tick++;
        }
    }

    // Always composite the display
    compositeDisplay(w, h);
}

// ── Interaction ───────────────────────────────────────────────

void IslandSimulator::onScroll(double, double yoff, bool ctrl, bool shift, bool alt) {
    if (!ctrl && !shift && !alt) {
        m_zoom *= (yoff > 0) ? 1.1 : 0.9;
        m_zoom = std::max(0.5, std::min(50.0, m_zoom));
    }
}

void IslandSimulator::onDrag(double dx, double dy) {
    double scale = 1.0 / (m_zoom * m_viewW);
    m_centerX -= dx * scale;
    m_centerY += dy * scale;
}

// ── Custom UI ─────────────────────────────────────────────────

void IslandSimulator::drawCustomUI() {
    // Mode selector
    int mode = (int)m_displayMode;
    if (ImGui::BeginCombo("View Layer", DISPLAY_MODE_NAMES[mode])) {
        for (int i = 0; i < (int)DisplayMode::COUNT; i++) {
            // Phase 1: only terrain, ocean surface, atmo surface are meaningful
            if (ImGui::Selectable(DISPLAY_MODE_NAMES[i], i == mode)) {
                m_displayMode = (DisplayMode)i;
                // Switch colormap to layer default
                if (i > 0 && i <= NUM_LAYERS) {
                    m_colormap.select(m_layers[i - 1].default_colormap);
                }
            }
        }
        ImGui::EndCombo();
    }

    // Simulation controls
    if (ImGui::CollapsingHeader("Simulation", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::Button(m_playing ? "Pause" : "Play")) {
            m_playing = !m_playing;
        }
        ImGui::SameLine();
        if (ImGui::Button("Step")) {
            // Single tick
            for (auto& layer : m_layers) {
                if (layer.active && (m_tick % layer.tick_interval == 0)) {
                    dispatchLayer(layer);
                }
            }
            m_tick++;
        }
        ImGui::Text("Tick: %d (%.1f min simulated)", m_tick, m_tick * m_physDt / 60.0f);

        // Colormap
        if (ImGui::BeginCombo("Colormap", m_colormap.name(m_colormap.selected()))) {
            for (int i = 0; i < m_colormap.count(); i++) {
                if (ImGui::Selectable(m_colormap.name(i), i == m_colormap.selected())) {
                    m_colormap.select(i);
                }
            }
            ImGui::EndCombo();
        }

        ImGui::Checkbox("Show coastline", &m_showCoastline);
    }

    // Terrain controls
    if (ImGui::CollapsingHeader("Terrain")) {
        if (ImGui::Button("Regenerate")) {
            m_terrainDirty = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Rebuild terrain and reset all simulation layers");
        }
    }

    // Error display
    if (!m_lastError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
        ImGui::TextWrapped("Error: %s", m_lastError.c_str());
        ImGui::PopStyleColor();
    }
}
```

- [ ] **Step 2: Add source files to CMakeLists.txt**

In `CMakeLists.txt`, in the `add_executable` block, add after the `src/systems/pendulum_phase_space.cpp` line:

```
    src/systems/island_simulator.cpp src/systems/island_layer_shaders.cpp
```

In `tests/CMakeLists.txt`, add after the `pendulum_phase_space.cpp` line:

```
    ${CMAKE_SOURCE_DIR}/src/systems/island_simulator.cpp
    ${CMAKE_SOURCE_DIR}/src/systems/island_layer_shaders.cpp
```

- [ ] **Step 3: Build and verify**

Run: `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`
Expected: BUILD SUCCEEDED

- [ ] **Step 4: Commit**

```bash
cd C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer
git add src/systems/island_simulator.h src/systems/island_simulator.cpp src/systems/island_layer_shaders.cpp CMakeLists.txt tests/CMakeLists.txt
git commit -m "feat: add IslandSimulator Phase 1 — terrain, ocean surface, atmo surface

Co-Authored-By: Claude Opus 4.6 (1M context) <noreply@anthropic.com>"
```

---

### Task 4: Wire IslandSimulator into App

**Files:**
- Modify: `src/app.cpp`

- [ ] **Step 1: Add include and system registration**

In `src/app.cpp`, add include after the existing system includes:

```cpp
#include "systems/island_simulator.h"
```

In `App::init()`, add before the ComplexFractal line:

```cpp
    m_systems.push_back(std::make_unique<IslandSimulator>());
```

Update `m_currentSystem` to still point at ComplexFractal (now index 3):

```cpp
    m_currentSystem = 3; // start on fractal
```

- [ ] **Step 2: Add IslandSimulator custom UI forwarding**

In `App::drawSystemPanel()`, after the PendulumPhaseSpace custom UI block, add:

```cpp
    auto* island = dynamic_cast<IslandSimulator*>(m_systems[m_currentSystem].get());
    if (island) {
        ImGui::Separator();
        island->drawCustomUI();
    }
```

- [ ] **Step 3: Build and verify**

Run: `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`
Expected: BUILD SUCCEEDED

- [ ] **Step 4: Commit**

```bash
cd C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer
git add src/app.cpp
git commit -m "feat: wire IslandSimulator into App system list

Co-Authored-By: Claude Opus 4.6 (1M context) <noreply@anthropic.com>"
```

---

### Task 5: Integration test and fixes

**Files:**
- Possibly modify any of the above files based on test results

- [ ] **Step 1: Run the app**

Run: `cd C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer/build && timeout 5 ./DynamicSystemsExplorer.exe 2>&1`

Check stderr for shader compilation errors. The app starts on ComplexFractal — switch to "Island Simulator" via the System dropdown.

- [ ] **Step 2: Verify terrain renders**

Switch to Island Simulator. The viewport should show a colored island (blue ocean, green land, white peaks). If terrain is blank, check stderr for GLSL errors.

- [ ] **Step 3: Verify simulation runs**

Click "Play" in the Simulation section. Switch view to "Ocean Surface" — should show developing current patterns. Switch to "Atmo Surface" — should show wind field influenced by terrain. Tick counter should advance.

- [ ] **Step 4: Verify interactions**

- Scroll to zoom in/out on the island
- Drag to pan
- Change terrain params (seed, peak_count) and click "Regenerate"
- Toggle coastline overlay

- [ ] **Step 5: Run diagnostic test**

Run: `cd C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer/build && ./tests/diagnostic_test.exe 2>&1 | tail -5`

All existing tests should still pass.

- [ ] **Step 6: Fix any issues found and commit**

```bash
cd C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer
git add -A
git commit -m "fix: address issues found during island simulator Phase 1 testing

Co-Authored-By: Claude Opus 4.6 (1M context) <noreply@anthropic.com>"
```
