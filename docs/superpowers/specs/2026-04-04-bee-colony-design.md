# Bee Colony Simulator — Design Spec

## Overview

A GPU-accelerated bee colony simulator running as a new system within Dynamic Systems Explorer. Up to 50,000 individual bees as GPU particles moving on a 256×256 honeycomb grid. Players manage the hive by tuning worker type ratios and parameters. Simple per-bee logic runs entirely on GPU compute shaders.

Built in 4 phases: Phase 1 (hive grid + bees + basic roles + overview), Phase 2 (all roles + lifecycle + flowers), Phase 3 (player controls + predators + seasons + visualization), Phase 4 (colony stats + events + polish).

## Architecture

### Class: `BeeColony`

Extends `DynamicSystem` with `usesGpu() = true`. Two GPU data structures:

- **Hive grid** (256×256 RGBA32F texture): honeycomb cells storing type, resources, temperature, age
- **Bee particles** (SSBO, 50K max): each bee has position, velocity, role, state, energy, carried resource, target, age

Both updated by separate compute shaders each tick. A composite shader renders the visualization.

### Simulation Clock

- 1 tick = ~1 minute of simulated time
- 4000 ticks = 1 year (1000 per season)
- Default speed: 1-50 ticks per frame

## Hive Grid (RGBA32F, 256×256)

Each pixel = one honeycomb cell:
- R = cell type: 0=empty, 0.1=wax_comb, 0.2=honey, 0.4=pollen, 0.6=brood_egg, 0.65=brood_larva, 0.7=brood_pupa, 0.8=royal_jelly, 1.0=wax_cap
- G = fill level / development stage (0-1)
- B = temperature (°C, 20-40 range, maintained by heaters)
- A = age (ticks since last state change)

Initial state: 50×50 block of wax_comb cells in center, surrounded by empty. Some cells pre-filled with honey and brood.

## Bee Particle Buffer (SSBO)

```
// 48 bytes per bee (3 vec4s)
struct Bee {
    vec2 pos;        // position on grid (0-256)
    vec2 vel;        // velocity
    float role;      // 0=forager, 1=nurse, 2=builder, 3=guard, 4=heater, 5=scout, 6=queen, 7=drone, 8=larva
    float state;     // state machine step (0-5, role-specific)
    float energy;    // 0-1, dies at 0
    float carried;   // nectar/pollen being carried (0-1)
    float target_x;  // target destination
    float target_y;
    float age;       // ticks alive
    float flags;     // packed: bit0=outside_hive, bit1=has_target, bit2=alive
};
```

Max 50,000 bees. Starting colony: 500 bees.
Memory: 50,000 × 48 bytes = 2.4 MB SSBO.

## Bee Roles and Behaviours

### Forager (role=0)
States: 0=idle, 1=flying_out, 2=collecting, 3=flying_home, 4=depositing
- idle: pick known flower patch (from scout data) or random direction, set target
- flying_out: move toward target at speed 2.0, mark as outside hive
- collecting: at flower, fill carried over 10 ticks, deplete flower nectar
- flying_home: fly back to hive entrance (grid edge)
- depositing: walk to nearest empty/partial honey cell, deposit carried, idle
- Energy cost: 0.001/tick while flying (highest of all roles)

### Nurse (role=1)
States: 0=idle, 1=finding_larva, 2=feeding
- idle: wander near brood area (cells with type 0.6-0.7)
- finding_larva: locate nearest brood cell with development < 0.5
- feeding: at brood cell, transfer food (consume honey from nearby cell), advance brood development
- Energy cost: 0.0003/tick

### Builder (role=2)
States: 0=idle, 1=finding_site, 2=building
- idle: wander near hive edge
- finding_site: find empty cell adjacent to existing comb
- building: consume 0.01 honey (wax production), convert empty cell to wax_comb
- Energy cost: 0.0005/tick

### Guard (role=3)
States: 0=patrolling, 1=alerting, 2=attacking
- patrolling: walk near hive entrance (grid edge where comb meets empty)
- alerting: if predator detected within 20 cells, signal (increase aggression flag)
- attacking: move toward predator, deal damage proportional to guard count in area
- Energy cost: 0.0004/tick

### Heater (role=4)
States: 0=idle, 1=finding_cold, 2=heating
- idle: check brood area temperatures
- finding_cold: move to coldest brood cell below target temperature
- heating: at cell, increase temperature by 0.1°C/tick toward target
- Energy cost: 0.0005/tick (vibrating muscles)

### Scout (role=5)
States: 0=idle, 1=exploring, 2=reporting
- idle: leave hive, pick random direction
- exploring: fly outward (speed 3.0, fastest), scan for flower patches
- reporting: return to hive, if found flowers set them as known for foragers
- Energy cost: 0.0015/tick (long flights)

### Queen (role=6, exactly 1)
States: 0=laying, 1=resting
- laying: walk to empty comb cell, lay egg (set type=0.6 brood_egg) every 5 ticks
- resting: when energy < 0.3, rest to recover (nurses feed her)
- Laying rate depends on: food supply, available comb space, nurse attention
- Lifespan: infinite (unless starved)

### Drone (role=7)
States: 0=eating, 1=wandering
- eating: consume honey at 2× worker rate
- wandering: wander randomly, no useful work
- Produced seasonally (spring/summer) when player enables drone production
- Lifespan: 1000 ticks

### Larva (role=8, not a real bee — tracked in brood cells)
Stages in cell type:
- Egg (type=0.6): 50 ticks, needs temperature > 30°C
- Larva (type=0.65): 100 ticks, needs nurse feeding (development advances when fed)
- Pupa (type=0.7): 150 ticks, sealed under wax cap, needs temperature > 32°C
- Emerge: development reaches 1.0, new adult bee spawned with role from player ratios

## External Environment

### Flower Patches (uniform buffer, max 20)
```
struct FlowerPatch {
    vec2 pos;        // world position (outside hive, distance 50-500 from center)
    float nectar;    // remaining nectar (0-1, regrows at 0.001/tick)
    float pollen;    // remaining pollen
    float quality;   // nectar richness
    int known;       // discovered by scout (1=yes)
};
```

Generated at startup: 8-15 patches at various distances. Closer patches found first by scouts. Nectar depletes with forager visits, regrows slowly. Seasonal: more flowers in spring/summer, fewer in autumn, none in winter.

### Weather
- Temperature: `20 + 10 * sin(2π * tick / 4000)` — warm summer, cold winter
- Rain: random periods that prevent foraging (bees stay in hive)
- Outside temperature affects hive edge cells (heaters must compensate)

### Predators
- Wasps: appear every ~500 ticks, attack entrance, steal honey if guards insufficient
- Bears: rare (every ~2000 ticks), destroy comb cells at edge, guards can drive away with enough numbers

## Player Controls

| Parameter | Range | Default | Effect |
|-----------|-------|---------|--------|
| forager_pct | 0-100 | 40 | % of new adults become foragers |
| nurse_pct | 0-100 | 25 | % become nurses |
| builder_pct | 0-100 | 10 | % become builders |
| guard_pct | 0-100 | 10 | % become guards |
| heater_pct | 0-100 | 10 | % become heaters |
| scout_pct | 0-100 | 5 | % become scouts |
| target_temp | 30-38 | 35 | Temperature heaters aim for (°C) |
| forager_range | 50-500 | 200 | Max foraging distance |
| guard_aggression | 0-1 | 0.5 | How quickly guards engage threats |
| drone_production | 0/1 | 0 | Allow drone production |
| ticks_per_frame | 1-50 | 5 | Simulation speed |

Ratios auto-normalize to 100%.

## Visualization Modes

### Mode 0: Hive Overview (default)
- Comb cells colored by type: gold=honey, orange=pollen, white/cream=brood stages, grey=empty comb, brown=wax cap
- Individual bees as small colored dots: red=forager, blue=nurse, yellow=builder, green=guard, orange=heater, purple=scout, white=queen (larger), grey=drone
- Cell fill level shown as brightness
- Temperature shown as subtle tint (blue=cold, normal=neutral, red=hot)
- Hive entrance visible as gap in comb at bottom edge
- Outside area shows returning/departing foragers

### Mode 1: Forager Map
- Zoomed out view showing hive (small) and flower patches (colored circles)
- Forager flight paths as fading colored trails
- Known vs unknown flowers (bright vs dim)
- Scout exploration paths
- Distance rings from hive

### Mode 2: Temperature Map
- Hive grid colored by temperature: blue (<28°C) → green (32°C) → yellow (35°C optimal) → red (>38°C)
- Heater bees visible as bright orange dots
- Brood cells highlighted (need temperature maintenance)
- Outside temperature shown at edges

### Mode 3: Resource Map
- Honey cells: gold intensity by fill level
- Pollen cells: orange intensity
- Empty comb: dark
- Brood: white circles
- Total storage bars overlaid

### Mode 4: Colony Stats
- Population breakdown bar chart (by role, stacked)
- Honey reserves over time (line graph via ImPlot)
- Brood count, hatching rate
- Queen laying rate
- Forager return rate
- Season indicator
- Threat level

## Files to Create/Modify

### New Files
- `src/systems/bee_colony.h` — BeeColony class, Bee struct, FlowerPatch struct
- `src/systems/bee_colony.cpp` — hive init, bee spawning, flower generation, economic logic, UI
- `src/systems/bee_shaders.cpp` — GPU shaders: hive update, bee behaviour, composite display

### Modified Files
- `CMakeLists.txt` — add new source files
- `src/app.cpp` — add BeeColony to system list
- `tests/CMakeLists.txt` — add to test executables

## Build Phases

### Phase 1: Hive Grid + Bees + Basic Roles + Overview
- Hive grid texture with cell types
- Bee SSBO with forager, nurse, builder behaviour
- Queen laying eggs, brood development
- Hive overview visualization
- Basic flower patches (fixed positions)

### Phase 2: All Roles + Lifecycle + Flowers
- Guard, heater, scout behaviours
- Drone production
- Full larva lifecycle (egg → larva → pupa → adult)
- Scout discovery → forager targeting
- Flower depletion and regrowth
- Forager map visualization

### Phase 3: Player Controls + Predators + Seasons
- Role ratio sliders with auto-normalize
- All parameter controls
- Seasonal weather cycle
- Wasp and bear attacks
- Temperature and resource map modes

### Phase 4: Colony Stats + Events + Polish
- Population graphs over time (ImPlot)
- Swarming event (colony splits when too large)
- Disease (varroa mite, affects brood survival)
- Robbing (other colony attacks)
- Colony stats visualization mode

## Testing

Per phase:
- Verify hive grid initializes with correct cell types
- Verify bees move and change state
- Verify foragers collect and deposit
- Verify brood develops and new bees emerge
- Verify queen lays eggs at correct rate
- Verify role ratios affect new bee assignment
- Verify no NaN/overflow in bee positions
- Verify colony survives 4000 ticks (1 year) with default settings
- Verify colony collapses with 100% drones (no workers)
