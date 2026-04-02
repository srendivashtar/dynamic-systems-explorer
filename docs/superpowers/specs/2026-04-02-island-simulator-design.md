# Tropical Island Simulator — Design Spec

## Overview

A physically-based tropical island simulator running as a new system within Dynamic Systems Explorer. A static parametric terrain feeds 12 dynamic simulation layers (ocean, atmosphere, terrestrial, marine life), each computed by GPU shaders and viewable independently via a mode dropdown. The system targets accuracy over speed — layers update at varying tick rates and the simulation does not need to run in real-time.

Built in 4 phases: Phase 1 (terrain + ocean/atmo surface), Phase 2 (full ocean/atmo stacks + rain), Phase 3 (soil + flora + fauna), Phase 4 (reef + pelagic).

## Architecture

### Internal Decomposition

`IslandSimulator` extends `DynamicSystem` with `usesGpu() = true`, but internally delegates to a data-driven layer system rather than managing all 12 layers monolithically.

**`SimulationLayer` struct:**
```cpp
struct SimulationLayer {
    LayerId id;
    const char* name;
    int tick_interval;
    std::vector<LayerId> reads;  // dependency list
    GLuint program = 0;         // compiled compute shader
    GLuint tex[2] = {0, 0};    // ping-pong pair
    int current = 0;            // which tex is "current"
    int default_colormap;       // index into ColormapManager

    GLuint readTex()  const { return tex[current]; }
    GLuint writeTex() const { return tex[1 - current]; }
    void swap() { current = 1 - current; }
};
```

`IslandSimulator` owns a `std::array<SimulationLayer, 12>` plus the terrain texture. The dependency graph is encoded as data (the `reads` vector), and the update order is determined by topological sort at initialization. The tick loop becomes:
```
for (auto& layer : sorted_layers)
    if (tick % layer.tick_interval == 0)
        layer.dispatch(tick, dependency_textures);
```

This avoids a god class while keeping `IslandSimulator` as the single `DynamicSystem` subclass for app integration.

### Texture Management

All 12 layer texture pairs are allocated at initialization (zero-filled), even if only Phase 1 shaders are active. This means later-phase shaders that read not-yet-implemented layers get zeros rather than crashing on unbound textures.

**Ping-pong buffering:** Each layer reads from `readTex()` of its dependencies and writes to its own `writeTex()`. After dispatch + memory barrier, call `swap()`. This eliminates read-write hazards without copies.

**Memory barrier:** Between each layer dispatch, issue `glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT)`. The `TEXTURE_FETCH_BARRIER_BIT` is required because downstream shaders read via `sampler2D`, not `image2D`.

**VRAM budget:** 24 RGBA32F textures at 512x512 = 96 MB + 4 MB terrain = 100 MB. At 1024x1024 = ~400 MB. Default grid_res capped at 512; UI warns at 1024.

### Shader Organization

Each layer's GLSL body is a separate raw string constant (not generated programmatically — physics code must be readable and debuggable). A shared preamble provides common uniforms, terrain sampling helpers, and coordinate mapping. The builder concatenates:
```
buildIslandShader(LayerId) → common_header + common_uniforms + common_functions + layer_body[id]
```

Shaders are compiled lazily per phase: Phase 1 compiles terrain + ocean_surface + atmo_surface. Later-phase shaders compile when first enabled.

### Data Flow

```
Terrain (static)
  |
  +---> Ocean Surface <---> Atmo Surface
  |         |                    |
  |    Ocean Mid            Atmo Mid
  |         |                    |
  |    Ocean Deep           Atmo Upper
  |         |                    |
  |         +--- SST -----> Reef/Benthic
  |         |                    |
  |         +--- currents -> Pelagic
  |                              |
  +---> Soil <--- rain from Atmo Surface
  |       |  \
  |       |   +--- sediment ---> coastal ocean ---> Reef (turbidity penalty)
  |     Flora (roots reduce erosion)
  |       |
  |     Fauna
```

### Texture Format

All layer textures are `RGBA32F` at the terrain grid resolution. Each layer uses 4 channels for its primary quantities. Terrain is also `RGBA32F`:
- R = elevation (negative = bathymetry, meters)
- G = soil type (0-1 classification)
- B = slope (computed from elevation gradient)
- A = distance to coastline (computed via jump-flood algorithm)

## Terrain Generation

### Parameters

| Parameter | ID | Range | Default | Description |
|-----------|----|-------|---------|-------------|
| Seed | `seed` | 0-99999 | 42 | Deterministic noise seed |
| Island radius | `island_radius` | 0.1-1.0 | 0.4 | Fraction of grid occupied by island |
| Peak count | `peak_count` | 1-5 | 2 | Number of volcanic peaks |
| Peak height | `peak_height` | 100-3000 | 800 | Maximum elevation in meters |
| Reef width | `reef_width` | 0.0-0.3 | 0.1 | Shallow shelf width around island |
| Bay depth | `bay_depth` | 0.0-0.5 | 0.2 | Coastal indentation factor |
| Grid resolution | `grid_res` | 128-1024 | 512 | Texture dimension (NxN). Warning shown above 512. |

### Generation Algorithm

Compute shader using layered simplex noise:
1. Generate radial falloff from grid center (controls island shape)
2. Place `peak_count` peaks at random positions within falloff radius (seeded)
3. Layer 4 octaves of simplex noise for terrain detail
4. Apply coastal shelf for reef zone (shallow bathymetry ring)
5. Carve bays using directional noise modulation
6. Compute derived channels: slope from central-difference gradient, distance-to-coast via jump-flood algorithm (JFA — standard O(log N) GPU approach, avoids naive O(N^2))

Output: single `RGBA32F` texture, immutable until "Regenerate" is pressed.

## Numerical Methods

### CFL Constraint for Fluid Layers

The ocean surface and atmosphere surface layers use semi-implicit time integration to avoid CFL blowup:
- **Pressure/height terms:** implicit (backward Euler) — unconditionally stable
- **Advection terms:** explicit with upwind scheme
- **Physical dt per tick:** 60 seconds (1 minute of simulated time per tick)
- **Grid cell size:** derived from grid_res and a fixed domain size of 20 km × 20 km, giving ~39 m/cell at 512 resolution

For shallow water: wave speed = sqrt(g*h) ≈ 200 m/s at h=4000m. With implicit pressure this does not constrain dt. Explicit advection CFL: dt < dx/u_max. With dx=39m and typical currents < 2 m/s, CFL = 19.5s, well above the effective explicit substep.

Each fluid tick internally substeps the explicit advection if needed: `n_substeps = ceil(u_max * dt / dx)`.

### Upwind Schemes

Soil moisture transport uses an upwind advection scheme on the terrain gradient (not diffusion, which would move water uphill). The velocity field is `-k * grad(elevation)`, and the upwind flux selects the donor cell based on flow direction.

### Population Dynamics Stability

Fauna predator-prey uses ratio-dependent functional response instead of classic Lotka-Volterra mass-action:
```
predation = a * prey / (prey + b * predator)
```
This prevents unrealistic oscillation explosions. All population values are clamped to [0, carrying_capacity] after each step.

### Temporal Interpolation

Layers with long tick intervals (atmo_upper at 20 ticks, fauna at 50, pelagic at 100) provide linearly interpolated fields between updates to avoid visible jerks in downstream layers. The interpolation uses the previous and current state: `field = mix(prev, curr, fract)` where `fract = (tick % interval) / interval`.

### Conservation

Ocean-atmosphere water/energy exchange includes a global conservation correction applied once per tick: total evaporated water mass is tracked and balanced against total precipitation, with any residual redistributed proportionally. This prevents unbounded humidity accumulation or ocean heat loss over long runs.

## Dynamic Layers

### Layer 1: Ocean Surface

**Channels:** velocity.x, velocity.y, wave_height, SST (sea surface temperature)

**Physics:** Semi-implicit shallow-water equations on the bathymetry grid.
- Momentum: `du/dt = -g * dh/dx + wind_stress/depth - friction*u + coriolis*v` (pressure implicit, advection explicit-upwind)
- Continuity: `dh/dt = -d(hu)/dx - d(hv)/dy`
- SST: advection + solar heating (latitude/time) + cooling (evaporation proportional to wind speed)
- Wind stress from Atmo Surface layer (drag coefficient * wind_speed^2)
- Terrain bathymetry constrains depth; land cells are masked
- Receives terrestrial sediment from soil layer at coastal cells (increases turbidity channel, forwarded to reef)

**Tick rate:** every tick

**Reads:** terrain, atmo_surface, ocean_mid, soil (coastal sediment)

### Layer 2: Ocean Mid-Depth

**Channels:** velocity.x, velocity.y, temperature, salinity

**Physics:** Thermohaline circulation driven by temperature and salinity gradients.
- Geostrophic velocity diagnosed from pressure gradient (T/S density), plus explicit continuity equation for mass conservation
- Temperature diffusion + vertical mixing with surface
- Salinity affected by evaporation (surface) and freshwater runoff (rain near coast)

**Tick rate:** every 5 ticks

**Reads:** terrain, ocean_surface, ocean_deep

### Layer 3: Ocean Deep

**Channels:** velocity.x, velocity.y, sediment_load, temperature

**Physics:** Slow bottom currents driven by density gradients.
- Bathymetry-following flow
- Sediment pickup from bottom shear stress (current velocity dependent), deposition in low-velocity areas
- Temperature nearly constant, slow diffusion from mid-depth

**Tick rate:** every 10 ticks

**Reads:** terrain, ocean_mid

### Layer 4: Atmosphere Surface

**Channels:** wind.x, wind.y, humidity, pressure

**Physics:** Semi-implicit 2D compressible flow with orographic forcing.
- Pressure gradient force drives wind (implicit pressure solve)
- Terrain deflects wind (orographic lift on windward slopes)
- Humidity picked up from ocean (evaporation ~ SST * wind_speed)
- Humidity lost as precipitation when lifted above condensation threshold (terrain altitude or convergence)
- Coriolis deflection (trade wind direction)
- Conservation: total evaporation balanced against total precipitation per tick

**Tick rate:** every tick

**Reads:** terrain, ocean_surface, atmo_mid

### Layer 5: Atmosphere Mid-Altitude

**Channels:** wind.x, wind.y, moisture, cloud_density

**Physics:** Trade wind belt + moisture transport.
- Background easterly trade wind (parameterized by latitude)
- Moisture advected from surface, condensation forms clouds
- Cloud density affects solar radiation reaching surface (feeds flora, SST)
- Orographic rain: moisture forced upward by terrain produces precipitation on windward side, rain shadow on leeward
- Reads interpolated atmo_upper fields between upper-layer updates

**Tick rate:** every 5 ticks

**Reads:** atmo_surface, atmo_upper (interpolated), ocean_surface

### Layer 6: Atmosphere Upper

**Channels:** wind.x, wind.y, pressure, temperature

**Physics:** Large-scale pressure systems.
- Slowly evolving high/low pressure cells (sinusoidal + noise)
- Drives the background wind pattern that atmo_mid and surface respond to
- Seasonal variation (parameterized time-of-year)
- Provides interpolated fields to downstream layers between updates

**Tick rate:** every 20 ticks

**Reads:** atmo_mid

### Layer 7: Soil

**Channels:** moisture, nutrients, erosion_depth, sediment

**Physics:** Hydrology + nutrient cycling.
- Moisture input from precipitation (atmo_surface humidity when above terrain)
- Moisture transport downslope via upwind advection on terrain gradient (NOT diffusion)
- Evapotranspiration proportional to flora density
- Nutrient cycling: decomposition adds nutrients, flora uptake removes them. **Tropical soil model:** nutrients are primarily stored in biomass, not soil. When flora density is low, nutrient leaching rate is high — deforestation causes rapid nutrient collapse.
- Erosion: slope * rainfall intensity * (1 / (1 + root_factor * flora_density)) — flora root systems resist erosion
- Eroded sediment transported to coastal cells feeds into ocean_surface turbidity

**Tick rate:** every 10 ticks

**Reads:** terrain, atmo_surface, flora

### Layer 8: Flora

**Channels:** density, type, canopy_height, health

**Physics:** Logistic growth with competition.
- Growth rate = f(soil_moisture, nutrients, sunlight, temperature)
- Sunlight reduced by cloud cover (atmo_mid) and aspect/slope (terrain)
- 6 vegetation types encoded in `type` channel:
  - **Strand** (coastal beach, low elevation, salt-tolerant) — stabilizes coastline
  - **Mangrove** (coastal, wet, brackish water interface)
  - **Wetland** (low-lying inland, high moisture) — filters sediment before reaching coast
  - **Rainforest** (mid-elevation, wet) — highest biomass and nutrient storage
  - **Cloud forest** (above ~800m) — fog interception, watershed hydrology
  - **Scrub/grassland** (high elevation, dry, or low nutrients)
- Type determined by dominant growth conditions at each cell
- Competition: total density capped, types compete for space
- Health reduced by drought (low soil moisture), storms (high wind), flooding

**Tick rate:** every 20 ticks

**Reads:** terrain, soil, atmo_surface

### Layer 9: Fauna

**Channels:** population, species_mix, migration_direction, stress

**Physics:** Predator-prey with ratio-dependent functional response.
- Species encoded as herbivore/omnivore/predator ratio in `species_mix`
- Herbivore population driven by flora density (carrying capacity)
- Predator-prey: `predation = a * prey / (prey + b * predator)` (ratio-dependent, prevents L-V oscillation blowup)
- All populations clamped to [0, carrying_capacity] after each step
- Migration: move toward higher food availability, away from high stress
- Stress from: habitat loss (low flora), extreme weather, overpopulation

**Tick rate:** every 50 ticks

**Reads:** terrain, flora, soil

### Layer 10: Reef / Benthic Ecosystem

**Channels:** coral_cover, algae_cover, invertebrate_density, reef_health

**Physics:** Coral growth and bleaching model.
- Coral growth rate peaks at SST 25-29C, zero below 18C
- **Bleaching:** cumulative thermal stress model (DHW analog). Stress accumulates when SST > 29C. Bleaching severity proportional to accumulated degree-heating-weeks, not a simple threshold. Brief excursions recover; sustained heat kills coral.
- **Light attenuation:** coral growth scaled by `exp(-k * depth)` where k = 0.04-0.1 /m (higher with turbidity from sediment)
- **Sedimentation penalty:** terrestrial sediment reaching coastal ocean suppresses coral growth and promotes algae. This is the critical deforestation-to-reef feedback.
- **Recovery:** post-bleaching coral regrows at ~5-10% per simulated year, further suppressed if SST stress or sedimentation persists
- Algae growth inversely proportional to grazer (invertebrate) pressure
- Invertebrates sustained by coral health + moderate wave energy
- Reef health = weighted combination of coral, invertebrate diversity, algae balance
- Only active in shallow water cells (bathymetry > -30m)

**Tick rate:** every 20 ticks

**Reads:** terrain, ocean_surface (SST, wave_height, turbidity), ocean_mid (temperature)

### Layer 11: Pelagic Marine Life

**Channels:** visitor_density, species_group, migration_direction, feeding_activity

**Physics:** Seasonal migration + foraging with 4 functional species groups.

- **Reef-associated feeders** (hawksbill turtles, reef sharks): attracted to healthy reef, forage on invertebrates and sponges. Present year-round if reef health is high.
- **Seagrass grazers** (green turtles, dugong): attracted to shallow sandy substrate near reef, not directly to coral. Nesting is coastal/beach (terrestrial interface).
- **Pelagic predators** (oceanic sharks, tuna): follow SST fronts and prey density gradients in open water. Visit reef edges for feeding.
- **Breeding migrants** (humpback whales): attracted to warm SST (22-28C) and sheltered shallow water for breeding. NOT feeding — they fast in tropical waters.

Each group has its own attraction function, optimal SST range, and seasonal modulation (sinusoidal with species-specific phase and amplitude).

Only active in ocean cells (negative elevation).

**Tick rate:** every 100 ticks

**Reads:** ocean_surface, ocean_mid, reef

## Simulation Clock

- Global tick counter, starting at 0. Each tick = 60 seconds of simulated time.
- Each tick, iterate through layers in topologically sorted order and update those whose tick interval divides the current tick
- Update order determined by topological sort of dependency graph at initialization
- Controls: Play/Pause toggle, single Step button, Speed slider (1-100 ticks per frame)
- Each layer stores double-buffered textures (ping-pong: read from readTex(), write to writeTex(), swap after dispatch)

## UI

### Systems Panel (left sidebar)

Uses `ImGui::CollapsingHeader` sections to manage the large number of controls:

**Mode dropdown** (always visible): selects which layer to visualize. Options:
- Terrain
- Ocean Surface / Ocean Mid / Ocean Deep
- Atmo Surface / Atmo Mid / Atmo Upper
- Soil / Flora / Fauna
- Reef Ecosystem / Pelagic Life

**Terrain section** (collapsible, default-collapsed after first generation):
- Sliders for all terrain parameters
- "Regenerate" button (rebuilds terrain, resets all layers)

**Simulation section** (collapsible, default-open):
- Play / Pause / Step buttons
- Speed slider (ticks per frame)
- Global tick counter and simulated time display
- Current layer stats (min/max/mean of displayed channel)

**Display section** (collapsible):
- Colormap selector (per-layer defaults, user-overridable)
- Checkbox to overlay terrain contour lines on current layer view
- Checkbox to overlay coastline outline

### Viewport

Displays the selected layer's texture via a compositing pass that writes to a dedicated display texture. `getTexture()` returns this composited texture (layer + optional overlays). Scroll to zoom, drag to pan.

### Colormaps per Layer

Each layer type has a default colormap:
- Terrain: custom elevation colors (blue for ocean, green-brown-white for land)
- Ocean layers: Ocean
- Atmosphere: Viridis
- Soil: Fire
- Flora: Green-White-Purple
- Fauna: Inferno
- Reef: Blue-White-Red
- Pelagic: Neon

User can override via colormap selector.

## Files to Create/Modify

### New Files
- `src/systems/island_simulator.h` — IslandSimulator class, SimulationLayer struct, LayerId enum, terrain params
- `src/systems/island_simulator.cpp` — terrain generation, simulation tick loop, layer dispatch, UI
- `src/systems/island_layer_shaders.cpp` — per-layer GLSL body strings + shared preamble builder

### Modified Files
- `CMakeLists.txt` — add new source files
- `src/app.cpp` — add IslandSimulator to system list, add custom UI forwarding
- `tests/CMakeLists.txt` — add new source files to diagnostic test

## Build Phases

### Phase 1: Foundation (terrain + ocean surface + atmo surface)
- SimulationLayer infrastructure, ping-pong textures, topological sort
- Terrain compute shader with parametric generation (including JFA for distance-to-coast)
- Ocean surface semi-implicit shallow-water solver
- Atmosphere surface wind + humidity with semi-implicit pressure
- Basic wind-ocean coupling (wind stress drives currents, evaporation drives humidity)
- Mode dropdown with 3 layers + terrain
- Play/Pause/Step controls
- All 12 texture pairs allocated (zero-filled) for forward compatibility

### Phase 2: Full Stacks + Rain
- Ocean mid-depth + deep layers
- Atmosphere mid + upper layers (with temporal interpolation for slow layers)
- Rain: humidity condensation -> precipitation on terrain
- Full ocean-atmosphere coupling with conservation correction
- 9 viewable layers

### Phase 3: Terrestrial Ecology
- Soil hydrology with upwind advection + tropical nutrient model
- Flora growth + competition (6 vegetation types including strand and wetland)
- Fauna predator-prey with ratio-dependent functional response
- Coupling: rain -> soil -> flora -> fauna
- Erosion-to-coast sediment pathway (soil -> ocean_surface turbidity)

### Phase 4: Marine Ecology
- Reef/benthic ecosystem (cumulative bleaching model, light attenuation, sedimentation penalty)
- Pelagic visitors (4 functional species groups with distinct behaviors)
- Coupling: SST + turbidity -> reef health, currents -> pelagic movement
- Full 12-layer system complete with deforestation-reef feedback loop

## Testing

Per phase:
- Verify terrain generates correctly for different parameter combinations
- Verify each layer's compute shader compiles and runs without GL errors
- Verify layer coupling: changing wind should visibly affect ocean currents
- Verify mode dropdown switches display correctly
- Verify Play/Pause/Step controls work
- Verify "Regenerate" resets all dynamic layers
- Verify zoom/pan work on all layer views
- Verify no NaN/inf propagation between layers (check with readback)
- Verify conservation: total water mass in ocean+atmosphere should remain approximately constant over 1000 ticks
- Verify deforestation feedback: reducing flora should increase soil erosion, increase coastal turbidity, reduce reef health
