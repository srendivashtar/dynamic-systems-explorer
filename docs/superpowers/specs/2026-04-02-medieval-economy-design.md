# Medieval Economy Simulator — Design Spec

## Overview

A medieval English economy simulator running as a new system within Dynamic Systems Explorer. A procedurally generated England-like landmass with ~200 settlements connected by roads and rivers. Continuous terrain/weather/agriculture on a GPU grid, discrete economic simulation (production, trade, markets, taxation) on a CPU settlement network. Observation-only with tunable parameters and data layer visualization.

Built in 4 phases: Phase 1 (terrain + weather + settlements + agriculture), Phase 2 (markets + trade + transport), Phase 3 (crafting + building + feudal system), Phase 4 (social dynamics + events + 3D scenic view).

## Architecture

### Class: `MedievalEconomy`

Extends `DynamicSystem` with `usesGpu() = true`. Hybrid GPU+CPU architecture:

- **GPU terrain grid** (512x512): elevation, soil, weather, crop growth, land use
- **CPU settlement network** (~200 nodes): population, goods, prices, skills, buildings
- **CPU economic tick**: production → market → trade → consumption → taxation → social

Each frame: GPU updates weather/soil/crops, CPU reads aggregate yields, runs economy, writes back changes. Settlement data stored in a structured buffer uploaded to GPU for visualization.

### Simulation Clock

- 1 tick = 1 day of simulated time
- 365 ticks = 1 year
- Seasonal cycle drives weather, crop growth, trade patterns
- Default speed: 1-10 ticks per frame
- Preseed: configurable years (default 50 = ~18,000 ticks) to reach High Medieval state

## Terrain Grid

### Generation Parameters

| Parameter | ID | Range | Default | Description |
|-----------|----|-------|---------|-------------|
| Seed | `seed` | 0-99999 | 1066 | Terrain generation seed |
| Highland fraction | `highland_frac` | 0.1-0.5 | 0.3 | Fraction of land that is hilly/mountainous |
| River count | `river_count` | 3-15 | 8 | Major river systems |
| Coastline roughness | `coast_rough` | 0.0-1.0 | 0.5 | How irregular the coastline is |
| Soil fertility gradient | `fertility_grad` | 0.0-1.0 | 0.7 | South=fertile, North=poor gradient strength |
| Forest cover | `forest_init` | 0.2-0.8 | 0.5 | Initial forest density |
| Ore deposits | `ore_density` | 0.0-0.3 | 0.1 | Fraction of highland with mining potential |
| Grid resolution | `grid_res` | 256-1024 | 512 | Terrain grid size |

### Generation Algorithm

1. Generate landmass shape: elongated north-south blob (England-like aspect ratio) using domain-warped noise with radial falloff
2. Highland spine: Pennine-like ridge in the north, lower hills scattered via noise
3. Lowland south: flat fertile plains
4. River systems: start from highland, flow downhill to coast using gradient descent with noise perturbation
5. Soil fertility: base gradient (south > north) + river valley bonus + noise variation
6. Geology: ore deposits in highland regions (iron in north, tin in southwest, coal scattered)
7. Initial forest: dense everywhere except very high altitude and future field areas
8. Coastline: irregular with bays, estuaries at river mouths, natural harbours

### Terrain Texture (RGBA32F)
- R = elevation (0-1000m)
- G = soil fertility (0-1)
- B = geology (0 = none, 0.33 = iron, 0.66 = tin, 1.0 = coal)
- A = forest density (0-1)

### Weather Layer (RGBA32F, updated every tick)
- R = temperature (°C, seasonal cycle + latitude + elevation)
- G = rainfall (mm/day, seasonal + westerly bias + orographic)
- B = snow cover (0-1, accumulates below freezing, melts above)
- A = wind strength (for windmill efficiency)

Temperature model: `T = 15 + 10*sin(2π*day/365 - π/2) - elevation*0.006 - latitude*3 + noise`
Rainfall model: westerly wind drops moisture on western highlands, rain shadow in east. Seasonal variation.

### Agriculture Layer (RGBA32F, updated every 10 ticks)
- R = crop type (0=fallow, 0.25=wheat, 0.5=barley, 0.75=oats, 1.0=pasture)
- G = crop growth stage (0-1, 0=planted, 1=ready to harvest)
- B = yield estimate (based on accumulated growing conditions)
- A = labour input (0-1, from nearest settlement's available workforce)

Crop growth: `growth += growth_rate * soil * temp_factor * rain_factor * (1 - frost_damage)`
Harvest: when growth reaches 1.0 (autumn), yield is transferred to settlement storage.
Three-field rotation: each field cycles wheat→barley→fallow over 3 years.

### Land Use Layer (RGBA32F, updated every 50 ticks)
- R = use type (0=wilderness, 0.2=field, 0.4=pasture, 0.6=forest managed, 0.8=town, 1.0=road)
- G = owning settlement ID (normalized, 0 = unowned)
- B = road quality (0-1, only on road cells)
- A = building density (0-1, high in towns)

## Settlement Network (CPU)

### Settlement Structure

```cpp
struct Settlement {
    glm::vec2 pos;           // position on grid (UV coordinates)
    int type;                // 0=village, 1=market, 2=city, 3=port, 4=mine
    int population;          // households (1 household ≈ 5 people)
    float goods[12];         // stored quantities of each commodity
    float prices[12];        // local market price per unit
    float money;             // coins in circulation
    float skills[4];         // farming, crafting, trading, military (0-1)
    float culture;           // literacy + religious influence (0-1)
    float health;            // disease resistance (0-1)
    int lord;                // controlling manor index (-1 = free town)
    float taxRate;           // fraction of production taken by lord
    float buildings[5];      // church, mill, smithy, market_hall, walls (0-1 each)
    std::vector<int> connections; // indices of connected settlements
    std::vector<float> roadQuality; // quality of each connection (0-1)
    bool isRiverPort;        // on navigable river
    bool isCoastalPort;      // on coast
};
```

### 12 Commodities

| # | Good | Source | Transform | Primary Use |
|---|------|--------|-----------|-------------|
| 0 | Wheat | Arable field | → Bread (implicit) | Food staple |
| 1 | Barley | Arable field | → Ale (brewing) | Food, drink |
| 2 | Wool | Sheep pasture | → Cloth (weaving) | Trade good |
| 3 | Meat | Cattle/sheep slaughter | — | Food (luxury) |
| 4 | Timber | Forest cutting | → Buildings, fuel | Construction |
| 5 | Iron | Mining (iron deposits) | → Tools (smithing) | Industry |
| 6 | Cloth | Weaving (wool input) | — | Clothing, export |
| 7 | Tools | Smithing (iron + timber) | — | Farm/craft efficiency |
| 8 | Stone | Quarrying (highland) | — | Building (church, walls) |
| 9 | Fish | Coastal/river fishing | — | Food |
| 10 | Ale | Brewing (barley input) | — | Morale, trade |
| 11 | Luxury | Long-distance import | — | Lord/church, culture |

### Settlement Placement Algorithm

1. Place ~15 coastal ports at natural harbours (bays, river mouths)
2. Place ~5 mining settlements near ore deposits in highlands
3. Place ~20 market towns at river crossings and road junctions in fertile lowlands
4. Place ~3 cities at major river confluences or strategic positions
5. Fill remaining with ~150 villages in fertile areas, spaced ~5km apart
6. Generate road network: connect each settlement to 2-4 nearest neighbours, routing roads along valleys (avoid steep terrain)
7. Mark river ports: settlements within 2 cells of navigable river
8. Assign feudal lords: each city controls nearby market towns, each market town controls nearby villages

### Road Network

Roads have quality 0-1 affecting transport speed and cost:
- Dirt track (0.2): default for village connections
- Maintained road (0.5): between market towns
- Stone road (0.8): between cities, built with stone + labour investment
- River route (1.0): navigable waterway, highest capacity, lowest cost

Transport cost: `cost = distance / (quality + 0.1) * goods_weight`
River transport: 3× capacity, 0.3× cost compared to road
Coastal shipping: 10× capacity, 0.2× cost between ports

## Economic Simulation (CPU, per tick)

### Production Phase (every 10 ticks)

For each settlement, sum agricultural output from owned grid cells:
- Arable: `yield = base * soil_fertility * weather_factor * (1 + farming_skill*0.5) * (1 + tools*0.3)`
- Pastoral: `yield = pasture_area * herd_size * (1 + farming_skill*0.3)`
- Forestry: `yield = forest_cells * (1 - depletion_rate) * labour`
- Mining: `yield = ore_deposit * labour * tools * mining_skill`
- Fishing: `yield = coast_or_river * fishing_skill * weather_factor`
- Crafting: `cloth = wool * weaving_skill, tools = iron * timber * smithing_skill, ale = barley * brewing_skill`

### Market Phase (every tick)

Each market town (type >= 1) runs a price discovery:
```
for each good:
    supply = stored_quantity + incoming_from_villages
    demand = population * consumption_rate + outgoing_trade_orders
    price = base_price * (demand / max(supply, 0.1))^0.5
    price = clamp(price, base_price * 0.2, base_price * 5.0)
```

Villages sell surplus to nearest market at market price minus transport cost.

### Trade Phase (every tick)

For each road/river connection between market towns:
```
for each good:
    price_diff = dest.price - source.price - transport_cost
    if price_diff > 0:
        trade_volume = min(source.goods[i], road_capacity) * merchant_skill
        source.goods[i] -= trade_volume
        dest.goods[i] += trade_volume
        profit = trade_volume * price_diff
        source.money += profit * 0.5  // merchant keeps half
        dest.money -= trade_volume * dest.price[i]
```

Coastal/river trade: same logic but higher capacity and lower cost.

### Consumption Phase (every tick)

```
food_need = population * 0.1  // units per household per day
food_available = wheat + meat*2 + fish*1.5 + barley*0.5

if food_available >= food_need:
    population += growth_rate * population * (food_available / food_need - 1)
else:
    hunger = 1 - food_available / food_need
    population -= hunger * 0.01 * population  // starvation
    // migration: people leave for settlements with lower food prices
```

Also consume: cloth (1/year), tools (decay), ale (morale), timber (fuel in winter).

### Taxation Phase (every 30 ticks = monthly)

```
for each village with lord >= 0:
    tax = production_value * tax_rate
    lord_settlement.money += tax
    village.money -= tax

// Crown customs on long-distance trade
for each trade between cities:
    crown_revenue += trade_value * customs_rate
```

Lords spend money on: road improvement, building construction, military.

### Social Phase (every 30 ticks)

**Knowledge spread:**
```
for each connection:
    skill_diff = dest.skills - source.skills
    transfer = skill_diff * trade_volume * 0.001
    dest.skills += transfer (capped)
```

**Culture:** spreads from cities (churches, schools) outward along roads.

**Disease:** 
```
plague_risk = population_density * (1 - health) * trade_contact * random
if plague_risk > threshold:
    population *= (1 - severity)  // 10-40% mortality
    spreads to connected settlements with probability
```

**Migration:** people move from low-wage/high-price settlements to high-wage/low-price ones, proportional to the difference and road quality.

## Events System

Configurable event frequency:
- **Plague** (every ~100 years): spreads along trade routes, devastating
- **Bad harvest** (every ~7 years): regional crop failure from weather
- **War** (every ~30 years): disrupts trade, conscripts labour, destroys buildings
- **Innovation** (every ~20 years): farming technique boost, watermill, better plough
- **Market charter** (when conditions met): village → market town upgrade
- **Road building** (lord investment): improve road quality between settlements

## Visualization

### Data Layer Views (mode dropdown)

| View | Description |
|------|-------------|
| Terrain | Elevation, rivers, coast, settlements as dots |
| Food | Green=surplus, Red=deficit per settlement, field patterns |
| Wealth | Gold=rich, Brown=poor, coin icon size |
| Trade Flow | Animated arrows along roads showing goods movement |
| Population | Dot size = population, color = growth/decline |
| Prices | Heatmap of selected commodity price, interpolated between settlements |
| Knowledge | Skill level heatmap (farming/crafting/trading) |
| Disease | Red zones of active plague, grey = recovered |
| Land Use | Fields (gold), Pasture (green), Forest (dark green), Towns (brown) |
| Feudal Map | Colored by lord territory, borders shown |

### 3D Scenic View

Ray-marched terrain with:
- Green lowland fields in strip-farming patterns
- Brown ploughed earth in autumn/spring
- Golden wheat at harvest time
- White snow in winter highlands
- Towns: procedural church spire, clustered houses, market square
- Roads: brown lines following terrain
- Rivers: blue ribbons with bridges at road crossings
- Carts: small moving dots on roads (direction of trade flow)
- Ships: dots moving along coast and rivers
- Smoke: wispy particles from town chimneys
- Seasonal foliage changes

## Files to Create/Modify

### New Files
- `src/systems/medieval_economy.h` — class, Settlement struct, commodity enum
- `src/systems/medieval_economy.cpp` — terrain gen, settlement placement, economic simulation, UI
- `src/systems/medieval_shaders.cpp` — GPU shader sources (terrain gen, weather, agriculture, land use, visualization)

### Modified Files
- `CMakeLists.txt` — add new source files
- `src/app.cpp` — add MedievalEconomy to system list
- `tests/CMakeLists.txt` — add to test executables

## Build Phases

### Phase 1: Terrain + Weather + Settlements + Agriculture
- Procedural England terrain generation (GPU)
- Seasonal weather cycle (GPU)
- Settlement placement algorithm (CPU)
- Road/river network generation
- Basic crop growth on arable fields
- Food production → settlement storage
- Terrain + Land Use visualization layers

### Phase 2: Markets + Trade + Transport
- Market price discovery per settlement
- Trade along road/river network
- Transport capacity and cost model
- Coastal shipping between ports
- Food + Wealth + Trade Flow visualization
- Population growth/decline from food supply

### Phase 3: Crafting + Building + Feudal System
- Wool→Cloth, Iron→Tools, Barley→Ale craft chains
- Building construction (church, mill, smithy, market hall, walls)
- Feudal hierarchy: lord taxation, village control
- Settlement type upgrades (village→market town)
- Feudal Map + Knowledge visualization

### Phase 4: Social Dynamics + Events + 3D View
- Knowledge/skill spread along trade routes
- Culture and literacy propagation
- Disease/plague system
- Migration between settlements
- Event system (plague, war, famine, innovation)
- 3D scenic view with seasonal rendering
- Full visualization suite

## Testing

Per phase:
- Verify terrain generates plausible England-like landmass
- Verify settlements placed at sensible geographic locations
- Verify crop growth responds to weather and soil
- Verify market prices respond to supply/demand
- Verify trade flows from surplus to deficit areas
- Verify population grows with food surplus, declines with shortage
- Verify no NaN/overflow in economic calculations
- Verify visualization layers display meaningful data
