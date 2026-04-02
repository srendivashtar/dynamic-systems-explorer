# Tropical Island Simulator — Design Spec

## Overview

A physically-based tropical island simulator running as a new system within Dynamic Systems Explorer. A static parametric terrain feeds 12 dynamic simulation layers (ocean, atmosphere, terrestrial, marine life), each computed by GPU shaders and viewable independently via a mode dropdown. The system targets accuracy over speed — layers update at varying tick rates and the simulation does not need to run in real-time.

Built in 4 phases: Phase 1 (terrain + ocean/atmo surface), Phase 2 (full ocean/atmo stacks + rain), Phase 3 (soil + flora + fauna), Phase 4 (reef + pelagic).

## Architecture

### Class: `IslandSimulator`

Extends `DynamicSystem` with `usesGpu() = true`. Follows the same pattern as `ComplexFractal` and `PendulumPhaseSpace`.

**Core components:**
- Terrain generator (compute shader, run once per regeneration)
- 11 dynamic layer shaders (each reads dependency textures, writes one output texture)
- Simulation clock (global tick counter, per-layer tick intervals)
- Mode selector (which layer texture to display)
- Overlay system (terrain contours over any layer)

### Data Flow

Layers couple through texture reads. Each layer reads its dependencies from the previous tick — no circular dependencies within a single tick.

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
  |       |
  |     Flora
  |       |
  |     Fauna
```

### Texture Format

All layer textures are `RGBA32F` at the terrain grid resolution. Each layer uses 4 channels for its primary quantities. Terrain is also `RGBA32F`:
- R = elevation (negative = bathymetry, meters)
- G = soil type (0–1 classification)
- B = slope (computed from elevation gradient)
- A = distance to coastline (normalized)

## Terrain Generation

### Parameters

| Parameter | ID | Range | Default | Description |
|-----------|----|-------|---------|-------------|
| Seed | `seed` | 0–99999 | 42 | Deterministic noise seed |
| Island radius | `island_radius` | 0.1–1.0 | 0.4 | Fraction of grid occupied by island |
| Peak count | `peak_count` | 1–5 | 2 | Number of volcanic peaks |
| Peak height | `peak_height` | 100–3000 | 800 | Maximum elevation in meters |
| Reef width | `reef_width` | 0.0–0.3 | 0.1 | Shallow shelf width around island |
| Bay depth | `bay_depth` | 0.0–0.5 | 0.2 | Coastal indentation factor |
| Grid resolution | `grid_res` | 128–1024 | 512 | Texture dimension (NxN) |

### Generation Algorithm

Compute shader using layered simplex noise:
1. Generate radial falloff from grid center (controls island shape)
2. Place `peak_count` peaks at random positions within falloff radius (seeded)
3. Layer 4 octaves of simplex noise for terrain detail
4. Apply coastal shelf for reef zone (shallow bathymetry ring)
5. Carve bays using directional noise modulation
6. Compute derived channels: slope from central-difference gradient, distance-to-coast via distance field

Output: single `RGBA32F` texture, immutable until "Regenerate" is pressed.

## Dynamic Layers

### Layer 1: Ocean Surface

**Channels:** velocity.x, velocity.y, wave_height, SST (sea surface temperature)

**Physics:** Simplified shallow-water equations on the bathymetry grid.
- Momentum: `du/dt = -g * dh/dx + wind_stress/depth - friction*u + coriolis*v`
- Continuity: `dh/dt = -d(hu)/dx - d(hv)/dy`
- SST: advection + solar heating (latitude/time) + cooling (evaporation proportional to wind speed)
- Wind stress from Atmo Surface layer (drag coefficient * wind_speed^2)
- Terrain bathymetry constrains depth; land cells are masked

**Tick rate:** every tick

**Reads:** terrain, atmo_surface, ocean_mid

### Layer 2: Ocean Mid-Depth

**Channels:** velocity.x, velocity.y, temperature, salinity

**Physics:** Thermohaline circulation driven by temperature and salinity gradients.
- Simplified geostrophic flow: velocity proportional to pressure gradient (from T/S density)
- Temperature diffusion + vertical mixing with surface
- Salinity affected by evaporation (surface) and freshwater runoff (rain near coast)

**Tick rate:** every 5 ticks

**Reads:** terrain, ocean_surface, ocean_deep

### Layer 3: Ocean Deep

**Channels:** velocity.x, velocity.y, sediment_load, temperature

**Physics:** Slow bottom currents driven by density gradients.
- Bathymetry-following flow
- Sediment pickup from slope erosion, deposition in low-velocity areas
- Temperature nearly constant, slow diffusion from mid-depth

**Tick rate:** every 10 ticks

**Reads:** terrain, ocean_mid

### Layer 4: Atmosphere Surface

**Channels:** wind.x, wind.y, humidity, pressure

**Physics:** 2D compressible flow with orographic forcing.
- Pressure gradient force drives wind
- Terrain deflects wind (orographic lift on windward slopes)
- Humidity picked up from ocean (evaporation ~ SST * wind_speed)
- Humidity lost as precipitation when lifted above condensation threshold (terrain altitude or convergence)
- Coriolis deflection (trade wind direction)

**Tick rate:** every tick

**Reads:** terrain, ocean_surface, atmo_mid

### Layer 5: Atmosphere Mid-Altitude

**Channels:** wind.x, wind.y, moisture, cloud_density

**Physics:** Trade wind belt + moisture transport.
- Background easterly trade wind (parameterized by latitude)
- Moisture advected from surface, condensation forms clouds
- Cloud density affects solar radiation reaching surface (feeds flora, SST)
- Orographic rain: moisture forced upward by terrain produces precipitation on windward side, rain shadow on leeward

**Tick rate:** every 5 ticks

**Reads:** atmo_surface, atmo_upper, ocean_surface

### Layer 6: Atmosphere Upper

**Channels:** wind.x, wind.y, pressure, temperature

**Physics:** Large-scale pressure systems.
- Slowly evolving high/low pressure cells (sinusoidal + noise)
- Drives the background wind pattern that atmo_mid and surface respond to
- Seasonal variation (parameterized time-of-year)

**Tick rate:** every 20 ticks

**Reads:** atmo_mid

### Layer 7: Soil

**Channels:** moisture, nutrients, erosion_depth, sediment

**Physics:** Hydrology + nutrient cycling.
- Moisture input from precipitation (atmo_surface humidity when above terrain)
- Moisture diffusion downslope (gravity-driven flow on terrain gradient)
- Evapotranspiration proportional to flora density
- Nutrient cycling: decomposition adds nutrients, flora uptake removes them
- Erosion: slope * rainfall intensity removes soil, deposited in low areas

**Tick rate:** every 10 ticks

**Reads:** terrain, atmo_surface, flora

### Layer 8: Flora

**Channels:** density, type, canopy_height, health

**Physics:** Logistic growth with competition.
- Growth rate = f(soil_moisture, nutrients, sunlight, temperature)
- Sunlight reduced by cloud cover (atmo_mid) and aspect/slope (terrain)
- 4 vegetation types encoded in `type` channel: mangrove (coastal, wet), rainforest (mid-elevation, wet), scrub (high elevation or dry), grassland (low nutrients)
- Type determined by dominant growth conditions
- Competition: total density capped, types compete for space
- Health reduced by drought (low soil moisture), storms (high wind), flooding

**Tick rate:** every 20 ticks

**Reads:** terrain, soil, atmo_surface

### Layer 9: Fauna

**Channels:** population, species_mix, migration_direction, stress

**Physics:** Predator-prey + habitat suitability.
- Species encoded as herbivore/omnivore/predator ratio in `species_mix`
- Herbivore population driven by flora density (carrying capacity)
- Predator population driven by herbivore density (Lotka-Volterra)
- Migration: move toward higher food availability, away from high stress
- Stress from: habitat loss (low flora), extreme weather, overpopulation

**Tick rate:** every 50 ticks

**Reads:** terrain, flora, soil

### Layer 10: Reef / Benthic Ecosystem

**Channels:** coral_cover, algae_cover, invertebrate_density, reef_health

**Physics:** Coral growth and bleaching model.
- Coral growth rate peaks at SST 25–29°C, zero below 18°C or above 30°C
- Bleaching: sustained SST > 30°C reduces coral_cover, increases algae
- Algae growth inversely proportional to grazer (invertebrate) pressure
- Invertebrates sustained by coral health + moderate wave energy
- Reef health = weighted combination of coral, invertebrate diversity, algae balance
- Only active in shallow water cells (bathymetry > -30m)

**Tick rate:** every 20 ticks

**Reads:** terrain, ocean_surface (SST, wave_height), ocean_mid (temperature)

### Layer 11: Pelagic Marine Life

**Channels:** visitor_density, species_type, migration_direction, feeding_activity

**Physics:** Seasonal migration + foraging.
- Migratory species (sharks, turtles, whales) encoded in `species_type`
- Arrival probability driven by: SST in optimal range (per species), current direction (transport), reef health (food)
- Turtles attracted to reef for nesting + feeding
- Sharks follow prey density gradients (reef invertebrates + pelagic fish)
- Whales follow temperature fronts (productive upwelling zones)
- Seasonal modulation: sinusoidal with species-specific phase
- Only active in ocean cells (negative elevation)

**Tick rate:** every 100 ticks

**Reads:** ocean_surface, ocean_mid, reef

## Simulation Clock

- Global tick counter, starting at 0
- Each tick, iterate through layers in dependency order and update those whose tick interval divides the current tick
- Update order per tick: atmo_upper → atmo_mid → atmo_surface → ocean_deep → ocean_mid → ocean_surface → soil → flora → fauna → reef → pelagic
- Controls: Play/Pause toggle, single Step button, Speed slider (1–100 ticks per frame)
- Each layer stores double-buffered textures (read from previous, write to current, swap after update)

## UI

### Systems Panel (left sidebar)

**Mode dropdown:** selects which layer to visualize. Options:
- Terrain
- Ocean Surface / Ocean Mid / Ocean Deep
- Atmo Surface / Atmo Mid / Atmo Upper
- Soil / Flora / Fauna
- Reef Ecosystem / Pelagic Life

**Terrain section** (always visible):
- Sliders for all terrain parameters
- "Regenerate" button (rebuilds terrain, resets all layers)

**Simulation section:**
- Play / Pause / Step buttons
- Speed slider (ticks per frame)
- Global tick counter display
- Current layer stats (min/max/mean of displayed channel)

**Overlay toggle:**
- Checkbox to overlay terrain contour lines on current layer view
- Checkbox to overlay coastline outline

### Viewport

Displays the selected layer's texture via `ImGui::Image`, same as fractal/pendulum. Scroll to zoom, drag to pan.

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
- `src/systems/island_simulator.h` — class declaration, layer enum, terrain params
- `src/systems/island_simulator.cpp` — terrain generation, simulation tick, UI, dispatch
- `src/systems/island_shaders.h` — GLSL source strings for terrain + all 11 layer shaders (or generated programmatically)
- `src/systems/island_shaders.cpp` — shader source builder functions

### Modified Files
- `CMakeLists.txt` — add new source files
- `src/app.cpp` — add IslandSimulator to system list, add custom UI forwarding
- `tests/CMakeLists.txt` — add new source files to diagnostic test

## Build Phases

### Phase 1: Foundation (terrain + ocean surface + atmo surface)
- Terrain compute shader with parametric generation
- Ocean surface shallow-water solver
- Atmosphere surface wind + humidity
- Basic wind→ocean coupling (wind stress drives currents)
- Mode dropdown with 3 layers + terrain
- Play/Pause/Step controls

### Phase 2: Full Stacks + Rain
- Ocean mid-depth + deep layers
- Atmosphere mid + upper layers
- Rain: humidity condensation → precipitation on terrain
- Full ocean-atmosphere coupling (evaporation ↔ wind ↔ currents)
- 9 viewable layers

### Phase 3: Terrestrial Ecology
- Soil hydrology + erosion
- Flora growth + competition
- Fauna predator-prey + migration
- Coupling: rain → soil → flora → fauna

### Phase 4: Marine Ecology
- Reef/benthic ecosystem (coral growth, bleaching, algae)
- Pelagic visitors (migration, foraging)
- Coupling: SST → reef health, currents → pelagic movement
- Full 12-layer system complete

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
