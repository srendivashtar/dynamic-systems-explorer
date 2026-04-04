#include "medieval_economy.h"
#include <sstream>

// ── Shared preamble for all medieval compute shaders ──────────

std::string buildMedShaderPreamble(int gridRes) {
    std::ostringstream s;
    s << "#version 430\n\n";
    s << "layout(local_size_x = 16, local_size_y = 16) in;\n";
    s << "layout(rgba32f, binding = 0) uniform image2D outTex;\n\n";
    s << "uniform int   u_grid_res;\n";
    s << "uniform sampler2D u_terrain;\n";
    s << "uniform int   u_tick;\n";
    s << "uniform int   u_day_of_year;\n\n";
    s << R"(
// ── Noise functions (med-prefixed to avoid collisions) ─────────

float medHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float medHash1(float p) {
    return fract(sin(p * 127.1) * 43758.5453);
}

float medNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = medHash(i);
    float b = medHash(i + vec2(1.0, 0.0));
    float c = medHash(i + vec2(0.0, 1.0));
    float d = medHash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float medFbm(vec2 p, int octaves) {
    float value = 0.0;
    float amplitude = 0.5;
    float frequency = 1.0;
    for (int i = 0; i < octaves; i++) {
        value += amplitude * medNoise(p * frequency);
        frequency *= 2.0;
        amplitude *= 0.5;
    }
    return value;
}

float medRidgedNoise(vec2 p, int octaves) {
    float value = 0.0;
    float amplitude = 0.6;
    float frequency = 1.0;
    float prev = 1.0;
    for (int i = 0; i < octaves; i++) {
        float n = 1.0 - abs(medNoise(p * frequency) * 2.0 - 1.0);
        n = n * n * prev;
        value += n * amplitude;
        prev = n;
        frequency *= 2.2;
        amplitude *= 0.5;
    }
    return value;
}

float medWarpedFbm(vec2 p, int octaves, float warpStrength) {
    vec2 q = vec2(medFbm(p + vec2(0.0, 0.0), 4),
                  medFbm(p + vec2(5.2, 1.3), 4));
    return medFbm(p + warpStrength * q, octaves);
}

// Sample terrain at normalized coords
vec4 medSampleTerrain(vec2 uv) {
    return texture(u_terrain, uv);
}

)";
    return s.str();
}

// ── Terrain generation shader ─────────────────────────────────

std::string buildMedTerrainShaderBody() {
    return R"(
uniform int   u_seed;
uniform float u_highland_frac;
uniform int   u_river_count;
uniform float u_fertility_grad;
uniform float u_forest_init;
uniform float u_ore_density;

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float seedF = float(u_seed);

    // ── LANDMASS SHAPE ────────────────────────────────────────
    // Elongated N-S shape (1.8:1 ratio) centered at (0.5, 0.5)
    vec2 center = vec2(0.5, 0.5);
    vec2 diff = uv - center;
    // Stretch x-axis to create elongated north-south shape
    float dx = diff.x * 1.8;
    float dy = diff.y;
    float radial = sqrt(dx * dx + dy * dy);

    // Domain-warped coastline for irregular shape
    vec2 warpSeed = uv * 6.0 + vec2(seedF * 0.13, seedF * 0.27);
    float coastWarp = medFbm(warpSeed, 5) * 0.15;
    // Add large-scale lobes for peninsulas and bays
    float angle = atan(diff.y, diff.x);
    coastWarp += 0.08 * sin(angle * 3.0 + seedF * 0.5);
    coastWarp += 0.05 * sin(angle * 5.0 + seedF * 1.7);
    // Widen southern portion slightly (like southern England)
    coastWarp += 0.04 * smoothstep(0.5, 0.7, uv.y);
    // Narrow in the middle (like a waist)
    coastWarp -= 0.03 * smoothstep(0.0, 1.0, 1.0 - abs(uv.y - 0.45) * 3.0);

    float landRadius = 0.35 + coastWarp;
    float landMask = smoothstep(landRadius, landRadius - 0.02, radial);

    // If ocean, write zeros and return
    if (landMask < 0.01) {
        imageStore(outTex, px, vec4(0.0, 0.0, 0.0, 0.0));
        return;
    }

    // ── BASE ELEVATION ────────────────────────────────────────
    // Gentle base with noise variation
    float baseElev = 50.0 + 30.0 * medFbm(uv * 4.0 + seedF * 0.1, 4);

    // ── HIGHLAND SPINE (upper portion, uv.y < 0.4) ───────────
    float highlandBlend = smoothstep(0.4, 0.2, uv.y) * u_highland_frac * 3.0;
    // Pennine-like ridge running roughly N-S through the center
    float ridgeCenter = 0.5 + 0.05 * sin(uv.y * 12.0 + seedF);
    float ridgeDist = abs(uv.x - ridgeCenter);
    float ridge = smoothstep(0.15, 0.02, ridgeDist);
    float ridgeHeight = medRidgedNoise(uv * 8.0 + seedF * 0.3, 5) * 600.0;
    float highland = highlandBlend * ridge * ridgeHeight;

    // Scattered hills in mid-latitude
    float scatteredHills = medFbm(uv * 10.0 + seedF * 0.7, 5) * 200.0;
    scatteredHills *= smoothstep(0.6, 0.3, uv.y) * 0.5;

    // ── LOWLAND SOUTH (uv.y > 0.6) ───────────────────────────
    float lowlandDamp = smoothstep(0.5, 0.8, uv.y);
    float lowlandElev = mix(baseElev, baseElev * 0.4, lowlandDamp);

    // Combine elevation
    float elevation = lowlandElev + highland + scatteredHills;
    // Fine detail noise
    elevation += medNoise(uv * 30.0 + seedF) * 15.0;
    // Apply land mask falloff near coast
    elevation *= landMask;
    // Clamp to valid range
    elevation = clamp(elevation, 0.0, 1000.0);

)" R"(

    // ── RIVERS ────────────────────────────────────────────────
    // Carve river channels flowing south from highlands
    float riverAccum = 0.0;
    for (int r = 0; r < 12; r++) {
        if (r >= u_river_count) break;
        // River source in highlands
        float rx = 0.3 + 0.4 * medHash1(seedF + float(r) * 17.3);
        float ry = 0.15 + 0.15 * medHash1(seedF + float(r) * 23.7);
        // Trace river path southward using noise-guided meander
        vec2 riverPos = vec2(rx, ry);
        float minDist = 999.0;
        for (int step = 0; step < 80; step++) {
            float meander = medNoise(riverPos * 8.0 + seedF) * 0.02 - 0.01;
            riverPos.x += meander;
            riverPos.y += 0.01; // flow south
            float d = length(uv - riverPos);
            float width = 0.004 + 0.002 * float(step) / 80.0; // widen downstream
            minDist = min(minDist, d / width);
        }
        float riverStrength = smoothstep(1.0, 0.3, minDist);
        riverAccum += riverStrength;
    }
    riverAccum = clamp(riverAccum, 0.0, 1.0);
    // Carve river channels into elevation
    elevation -= riverAccum * 30.0;
    elevation = max(elevation, 1.0); // keep above sea level

    // ── SOIL FERTILITY ────────────────────────────────────────
    // Gradient: south = fertile (1.0), north = poor (0.3)
    float latGrad = mix(0.3, 1.0, smoothstep(0.2, 0.8, uv.y));
    float soilBase = mix(1.0, latGrad, u_fertility_grad);
    // River valley bonus
    float riverBonus = riverAccum * 0.3;
    // Noise variation
    float soilNoise = medFbm(uv * 12.0 + seedF * 0.5, 4) * 0.2 - 0.1;
    // Lower fertility at high elevation
    float elevPenalty = smoothstep(300.0, 600.0, elevation) * 0.5;
    float soilFertility = clamp(soilBase + riverBonus + soilNoise - elevPenalty, 0.0, 1.0);

    // ── GEOLOGY (ore deposits) ────────────────────────────────
    // Ore only in highlands
    float oreChance = smoothstep(200.0, 400.0, elevation) * u_ore_density * 3.0;
    float oreNoise = medFbm(uv * 20.0 + seedF * 1.3, 4);
    float geology = 0.0;
    if (oreNoise > (1.0 - oreChance)) {
        // Determine ore type based on position + noise
        float oreType = medHash(uv * 50.0 + seedF);
        // Iron in the north
        float ironWeight = smoothstep(0.5, 0.2, uv.y);
        // Tin in the southwest
        float tinWeight = smoothstep(0.5, 0.8, uv.y) * smoothstep(0.5, 0.3, uv.x);
        // Coal scattered in midlands
        float coalWeight = 1.0 - ironWeight - tinWeight;
        coalWeight = max(coalWeight, 0.0);
        float totalWeight = ironWeight + tinWeight + coalWeight;
        ironWeight /= totalWeight;
        tinWeight /= totalWeight;
        // Assign ore type
        if (oreType < ironWeight) {
            geology = 0.33; // iron
        } else if (oreType < ironWeight + tinWeight) {
            geology = 0.66; // tin
        } else {
            geology = 1.0;  // coal
        }
    }

)" R"(

    // ── FOREST DENSITY ────────────────────────────────────────
    // Dense at mid-elevation, sparse at high and low
    float forestElev = 1.0 - smoothstep(100.0, 500.0, elevation);
    float forestLow  = smoothstep(10.0, 60.0, elevation);
    float forestBase = forestElev * forestLow * u_forest_init;
    float forestNoise = medFbm(uv * 8.0 + seedF * 0.9, 5);
    // Reduce forest in very flat fertile south (cleared for farming)
    float clearingFactor = smoothstep(0.7, 0.9, uv.y) * soilFertility * 0.3;
    float forest = clamp(forestBase * (0.5 + forestNoise) - clearingFactor, 0.0, 1.0);
    // No forest in rivers
    forest *= (1.0 - riverAccum);

    // ── OUTPUT ────────────────────────────────────────────────
    // R=elevation(0-1000m), G=soil_fertility(0-1), B=geology(0-1), A=forest(0-1)
    imageStore(outTex, px, vec4(elevation, soilFertility, geology, forest));
}
)";
}

// ── Weather simulation shader ─────────────────────────────────

std::string buildMedWeatherShaderBody() {
    return R"(
uniform sampler2D u_weather_prev;   // ping-pong previous frame

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);

    // Read terrain data
    vec4 terrain = texture(u_terrain, uv);
    float elevation = terrain.r;
    float forest    = terrain.a;

    // Previous weather state (for snow accumulation)
    vec4 prevWeather = texture(u_weather_prev, uv);
    float prevSnow   = prevWeather.b;

    // If ocean (elevation ~0), output mild defaults
    if (elevation < 1.0) {
        // Ocean: mild temperature, some rain, no snow
        float dayRad = 2.0 * 3.14159265 * float(u_day_of_year) / 365.0 - 1.5707963;
        float seaTemp = 12.0 + 5.0 * sin(dayRad);
        imageStore(outTex, px, vec4(seaTemp, 1.5, 0.0, 0.3));
        return;
    }

    // ── TEMPERATURE ──────────────────────────────────────────
    // T = 10 + 8*sin(2*pi*day/365 - pi/2) - elev*0.005 - (1-uv.y)*4 + noise
    float dayRad = 2.0 * 3.14159265 * float(u_day_of_year) / 365.0 - 1.5707963;
    float seasonalTemp = 10.0 + 8.0 * sin(dayRad);
    float elevCooling  = elevation * 0.005;
    float latCooling   = (1.0 - uv.y) * 4.0; // north is colder (uv.y=0 is top)
    float tempNoise    = (medNoise(uv * 20.0 + float(u_tick) * 0.01) - 0.5) * 3.0;
    float temperature  = seasonalTemp - elevCooling - latCooling + tempNoise;

    // ── RAINFALL ─────────────────────────────────────────────
    // Base seasonal rainfall
    float rainSeasonal = 1.5 + 0.8 * sin(dayRad + 1.0); // peaks in autumn/winter
    // Westerly bias: more rain on western side and at elevation
    float westernBias = step(uv.x, 0.5); // 1 if western half
    float orographic  = 1.0 + 0.5 * elevation / 500.0 * westernBias;
    // Rain shadow on eastern side of highlands
    float rainShadow  = 1.0 - 0.3 * smoothstep(0.5, 0.7, uv.x)
                             * smoothstep(100.0, 300.0, elevation);
    float rainNoise   = medNoise(uv * 15.0 + float(u_tick) * 0.02) * 0.5;
    float rainfall    = rainSeasonal * orographic * rainShadow + rainNoise;
    rainfall = max(rainfall, 0.0);
    // Forest increases local humidity slightly
    rainfall += forest * 0.1;

)" R"(

    // ── SNOW COVER ───────────────────────────────────────────
    // Accumulates below 0C, melts above 2C
    float snow = prevSnow;
    if (temperature < 0.0) {
        // Accumulate snow from rainfall
        snow += rainfall * 0.01;
    }
    if (temperature > 2.0) {
        // Melt rate proportional to temperature above 2C
        snow -= (temperature - 2.0) * 0.005;
    }
    snow = clamp(snow, 0.0, 1.0);

    // ── WIND ─────────────────────────────────────────────────
    // Prevailing westerly wind with seasonal and noise variation
    float baseWind = 0.4 + 0.2 * sin(dayRad + 0.5); // stronger in winter
    float windNoise = medNoise(uv * 10.0 + float(u_tick) * 0.03) * 0.3;
    // Higher elevation = more wind
    float elevWind = smoothstep(100.0, 500.0, elevation) * 0.2;
    float wind = baseWind + windNoise + elevWind;
    wind = clamp(wind, 0.0, 1.0);

    // ── OUTPUT ───────────────────────────────────────────────
    // R=temperature, G=rainfall, B=snow_cover, A=wind
    imageStore(outTex, px, vec4(temperature, rainfall, snow, wind));
}
)";
}

// ── Agriculture shader ────────────────────────────────────────

std::string buildMedAgricultureShaderBody() {
    return R"(
uniform sampler2D u_weather;
uniform sampler2D u_agri_prev;    // previous agriculture state (ping-pong)
uniform sampler2D u_land_use;

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);

    // Read inputs
    vec4 terrain  = texture(u_terrain, uv);
    vec4 weather  = texture(u_weather, uv);
    vec4 agriPrev = texture(u_agri_prev, uv);
    vec4 landUse  = texture(u_land_use, uv);

    float soil     = terrain.g;   // soil fertility
    float temp     = weather.r;   // temperature in Celsius
    float rain     = weather.g;   // rainfall mm/day
    float snow     = weather.b;   // snow cover
    float useType  = landUse.r;   // land use type

    float cropType = agriPrev.r;
    float growth   = agriPrev.g;
    float yield_   = agriPrev.b;
    float labour   = agriPrev.a;

    // Only active on field cells (land_use.r ~ 0.2)
    bool isField = (useType > 0.15 && useType < 0.25);

    if (!isField) {
        // Pass through non-field cells unchanged
        imageStore(outTex, px, agriPrev);
        return;
    }

    // ── GROWTH FACTORS ───────────────────────────────────────
    // Temperature factor: bell curve centered at 18C for wheat
    // temp_factor = exp(-((temp - 18)^2) / 50)
    float tempDiff = temp - 18.0;
    float tempFactor = exp(-(tempDiff * tempDiff) / 50.0);

    // Rain factor: bell curve centered at 2 mm/day
    // rain_factor = exp(-((rain - 2)^2) / 4)
    float rainDiff = rain - 2.0;
    float rainFactor = exp(-(rainDiff * rainDiff) / 4.0);

    // Frost damage: if temperature below 0, crops take damage
    float frost = step(temp, 0.0) * (1.0 - smoothstep(-5.0, 0.0, temp));

    // ── CROP GROWTH ──────────────────────────────────────────
    // growth += 0.003 * soil * temp_factor * rain_factor * (1 - frost)
    float growthInc = 0.003 * soil * tempFactor * rainFactor * (1.0 - frost);
    // Snow suppresses growth
    growthInc *= (1.0 - snow);
    // Labour multiplier (more labour = slightly faster growth)
    growthInc *= (0.7 + 0.3 * labour);

    growth += growthInc;

    // ── HARVEST ──────────────────────────────────────────────
    // When growth reaches 1.0: store yield and reset growth
    if (growth >= 1.0) {
        // Final yield based on accumulated conditions + soil
        yield_ = soil * (0.7 + 0.3 * labour);
        // Add some noise for realism
        yield_ *= 0.8 + 0.4 * medNoise(uv * 50.0 + float(u_tick) * 0.1);
        yield_ = clamp(yield_, 0.0, 1.0);
        // Reset growth for next season
        growth = 0.0;
    }

    // ── OUTPUT ───────────────────────────────────────────────
    // R=crop_type, G=growth, B=yield, A=labour
    imageStore(outTex, px, vec4(cropType, growth, yield_, labour));
}
)";
}

// ── Composite visualization shader ────────────────────────────

std::string buildMedCompositeShaderBody() {
    return R"(
uniform sampler2D u_weather;
uniform sampler2D u_agriculture;
uniform sampler2D u_land_use;
uniform sampler1D u_colormap;
uniform int   u_display_mode;  // 0=terrain,1=food,2=land_use,3=population,4=weather,5=trade_flow,6=wealth
uniform ivec2 u_resolution;

// Settlement/road/trade data via SSBOs (uniform arrays too large for GL limits)
uniform int u_settlement_count;
uniform int u_road_count;
uniform int u_trade_count;

layout(std430, binding = 0) buffer SettlementBuf {
    vec4 u_settlement_pos[];  // xy=position, z=type, w=population
};
layout(std430, binding = 1) buffer RoadBuf {
    vec4 u_road_seg[];        // xy=start UV, zw=end UV
};
layout(std430, binding = 2) buffer TradeBuf {
    vec4 u_trade_seg[];       // xy=start UV, zw=end UV
};
layout(std430, binding = 3) buffer TradeInfoBuf {
    vec4 u_trade_info[];      // x=volume, y=direction, zw=unused
};
layout(std430, binding = 4) buffer WealthBuf {
    vec4 u_settlement_wealth[]; // xy=position, z=money, w=unused
};

// ── Helper: distance from point to line segment ──────────────
float distToSegment(vec2 p, vec2 a, vec2 b) {
    vec2 ab = b - a;
    float len2 = dot(ab, ab);
    if (len2 < 0.000001) return length(p - a);
    float t = clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    vec2 proj = a + t * ab;
    return length(p - proj);
}

// ── Helper: settlement type color ────────────────────────────
vec3 settlementColor(float sType) {
    int t = int(sType + 0.5);
    if (t == 0) return vec3(0.6, 0.4, 0.2);  // village: brown
    if (t == 1) return vec3(0.8, 0.7, 0.2);  // market: gold
    if (t == 2) return vec3(0.9, 0.9, 0.9);  // city: white
    if (t == 3) return vec3(0.3, 0.5, 0.9);  // port: blue
    if (t == 4) return vec3(0.5, 0.5, 0.5);  // mine: grey
    return vec3(1.0, 0.0, 1.0);               // unknown: magenta
}

)" R"(

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);

    // Sample all layers
    vec4 terrain = texture(u_terrain, uv);
    vec4 weather = texture(u_weather, uv);
    vec4 agri    = texture(u_agriculture, uv);
    vec4 land    = texture(u_land_use, uv);

    float elevation = terrain.r;
    float soil      = terrain.g;
    float geology   = terrain.b;
    float forest    = terrain.a;
    float temp      = weather.r;
    float rain      = weather.g;
    float snow      = weather.b;

    vec3 color = vec3(0.0);

    // ── MODE 0: TERRAIN ──────────────────────────────────────
    if (u_display_mode == 0) {
        // Ocean
        if (elevation < 1.0) {
            color = vec3(0.15, 0.25, 0.5);
        } else {
            // Green lowlands to brown highlands
            vec3 lowland  = vec3(0.3, 0.55, 0.2);
            vec3 highland = vec3(0.55, 0.4, 0.25);
            vec3 peak     = vec3(0.6, 0.6, 0.55);
            float t1 = smoothstep(0.0, 300.0, elevation);
            float t2 = smoothstep(300.0, 700.0, elevation);
            color = mix(lowland, highland, t1);
            color = mix(color, peak, t2);

            // Forest overlay
            color = mix(color, vec3(0.15, 0.35, 0.1), forest * 0.6);

            // River highlight (low elevation in a channel = darker blue-green)
            // Detect rivers by checking if elevation is locally low
            float elevN = texture(u_terrain, uv + vec2(0.0, -1.0 / float(u_grid_res))).r;
            float elevS = texture(u_terrain, uv + vec2(0.0,  1.0 / float(u_grid_res))).r;
            float elevE = texture(u_terrain, uv + vec2( 1.0 / float(u_grid_res), 0.0)).r;
            float elevW = texture(u_terrain, uv + vec2(-1.0 / float(u_grid_res), 0.0)).r;
            float avgNeighbor = (elevN + elevS + elevE + elevW) * 0.25;
            float riverIndicator = smoothstep(0.0, 15.0, avgNeighbor - elevation);
            color = mix(color, vec3(0.2, 0.4, 0.7), riverIndicator * 0.8);

            // Snow overlay
            color = mix(color, vec3(0.95, 0.95, 1.0), snow * 0.9);
        }
    }

)" R"(

    // ── MODE 1: FOOD ─────────────────────────────────────────
    if (u_display_mode == 1) {
        if (elevation < 1.0) {
            color = vec3(0.1, 0.15, 0.3);
        } else {
            float yield_ = agri.b;
            float growth = agri.g;
            bool isField = (land.r > 0.15 && land.r < 0.25);
            if (isField) {
                // Green = good yield/growth, Red = deficit
                float surplus = yield_ * growth; // simple proxy
                color = mix(vec3(0.7, 0.2, 0.1), vec3(0.2, 0.7, 0.1), surplus);
            } else {
                // Non-field land: muted terrain
                color = vec3(0.3, 0.3, 0.25);
            }
        }
    }

    // ── MODE 2: LAND USE ─────────────────────────────────────
    if (u_display_mode == 2) {
        if (elevation < 1.0) {
            color = vec3(0.1, 0.15, 0.3);
        } else {
            float use = land.r;
            // 0=wilderness, 0.2=field, 0.4=pasture, 0.6=managed forest, 0.8=town, 1.0=road
            if (use < 0.1) {
                color = vec3(0.2, 0.25, 0.15);       // wilderness: dark green-brown
            } else if (use < 0.3) {
                color = vec3(0.85, 0.75, 0.3);       // field: gold
            } else if (use < 0.5) {
                color = vec3(0.35, 0.6, 0.25);       // pasture: green
            } else if (use < 0.7) {
                color = vec3(0.1, 0.25, 0.08);       // managed forest: dark green
            } else if (use < 0.9) {
                color = vec3(0.5, 0.35, 0.2);        // town: brown
            } else {
                color = vec3(0.45, 0.42, 0.38);      // road: grey-brown
            }
        }
    }

    // ── MODE 3: POPULATION ───────────────────────────────────
    if (u_display_mode == 3) {
        // Background: muted terrain
        if (elevation < 1.0) {
            color = vec3(0.1, 0.15, 0.3);
        } else {
            color = vec3(0.25, 0.25, 0.22);
        }
        // Settlement dots are drawn below (sized by population)
    }

)" R"(

    // ── MODE 4: WEATHER (temperature colormap) ───────────────
    if (u_display_mode == 4) {
        if (elevation < 1.0) {
            color = vec3(0.1, 0.15, 0.3);
        } else {
            // Map temperature to color: cold blue -> mild green -> hot red
            // Range roughly -10C to 25C
            float tNorm = clamp((temp + 10.0) / 35.0, 0.0, 1.0);
            // Use colormap sampler if available
            color = texture(u_colormap, tNorm).rgb;
            // Fallback manual colormap in case colormap is white/missing
            vec3 cold   = vec3(0.2, 0.3, 0.8);
            vec3 cool   = vec3(0.3, 0.6, 0.7);
            vec3 mild   = vec3(0.4, 0.7, 0.3);
            vec3 warm   = vec3(0.8, 0.7, 0.2);
            vec3 hot    = vec3(0.9, 0.3, 0.1);
            // Blend based on tNorm
            if (tNorm < 0.25) {
                color = mix(cold, cool, tNorm / 0.25);
            } else if (tNorm < 0.5) {
                color = mix(cool, mild, (tNorm - 0.25) / 0.25);
            } else if (tNorm < 0.75) {
                color = mix(mild, warm, (tNorm - 0.5) / 0.25);
            } else {
                color = mix(warm, hot, (tNorm - 0.75) / 0.25);
            }
            // Snow overlay
            color = mix(color, vec3(0.95, 0.95, 1.0), snow * 0.7);
        }
    }

    // ── MODE 5: TRADE FLOW ─────────────────────────────────────
    if (u_display_mode == 5) {
        // Dark background with terrain outline
        if (elevation < 1.0) {
            color = vec3(0.05, 0.08, 0.15);
        } else {
            color = vec3(0.12, 0.12, 0.10);
        }

        // Draw animated trade arrows along trade flow segments
        for (int i = 0; i < u_trade_count; i++) {
            vec2 tA = u_trade_seg[i].xy;
            vec2 tB = u_trade_seg[i].zw;
            float vol = u_trade_info[i].x;
            float dir = u_trade_info[i].y;

            // Flip direction if negative
            if (dir < 0.0) {
                vec2 tmp = tA;
                tA = tB;
                tB = tmp;
            }

            // Distance from pixel to trade segment
            vec2 ab = tB - tA;
            float len2 = dot(ab, ab);
            if (len2 < 0.000001) continue;
            float t = clamp(dot(uv - tA, ab) / len2, 0.0, 1.0);
            vec2 proj = tA + t * ab;
            float d = length(uv - proj);

            // Arrow width proportional to volume (clamped)
            float width = 0.002 + 0.001 * clamp(vol / 50.0, 0.0, 3.0);

            if (d < width) {
                // Animated flow: pulsing dots moving along the segment
                float segLen = sqrt(len2);
                float animSpeed = 2.0;
                float phase = t * segLen * 80.0 - float(u_tick) * animSpeed * 0.1;
                float pulse = 0.5 + 0.5 * sin(phase);

                // Brightness proportional to trade volume
                float brightness = clamp(vol / 30.0, 0.1, 1.0);
                float edge = smoothstep(width, width * 0.3, d);

                // Gold color for trade routes
                vec3 tradeColor = mix(vec3(0.6, 0.3, 0.1), vec3(1.0, 0.8, 0.2), brightness);
                tradeColor *= (0.5 + 0.5 * pulse);
                color = mix(color, tradeColor, edge * brightness);
            }
        }
    }

    // ── MODE 6: WEALTH ──────────────────────────────────────────
    if (u_display_mode == 6) {
        if (elevation < 1.0) {
            color = vec3(0.05, 0.08, 0.15);
        } else {
            // Interpolate wealth between settlements for a heatmap effect
            float totalWeight = 0.0;
            float weightedWealth = 0.0;

            for (int i = 0; i < u_settlement_count; i++) {
                vec2 sPos = u_settlement_wealth[i].xy;
                float sMoney = u_settlement_wealth[i].z;

                float d = length(uv - sPos);
                // Inverse-distance weighting with falloff
                float w = 1.0 / (d * d * 2000.0 + 0.1);
                totalWeight += w;
                weightedWealth += w * sMoney;
            }

            float avgWealth = (totalWeight > 0.0) ? weightedWealth / totalWeight : 0.0;

            // Map wealth to color: brown (poor) -> gold (rich)
            // Normalize: ~100 = moderate, ~1000+ = very rich
            float wealthNorm = clamp(avgWealth / 500.0, 0.0, 1.0);

            vec3 poor = vec3(0.3, 0.2, 0.1);    // brown
            vec3 moderate = vec3(0.6, 0.5, 0.2); // amber
            vec3 rich = vec3(0.9, 0.8, 0.2);     // gold

            if (wealthNorm < 0.5) {
                color = mix(poor, moderate, wealthNorm * 2.0);
            } else {
                color = mix(moderate, rich, (wealthNorm - 0.5) * 2.0);
            }
        }
    }

)" R"(

    // ── SETTLEMENT DOTS ──────────────────────────────────────
    // Rendered in all modes
    float dotAlpha = 0.0;
    vec3 dotColor = vec3(1.0);
    for (int i = 0; i < u_settlement_count; i++) {
        vec2 sPos = u_settlement_pos[i].xy;
        float sType = u_settlement_pos[i].z;
        float sPop  = u_settlement_pos[i].w;

        // Dot radius scaled by population
        // Villages: small, Cities: large
        float baseRadius = 0.003;
        float popScale = 0.001 * clamp(sPop / 500.0, 0.5, 5.0);
        float radius = baseRadius + popScale;

        // In population mode, make dots bigger
        if (u_display_mode == 3) {
            radius *= 2.0;
        }

        float d = length(uv - sPos);
        if (d < radius) {
            float edge = smoothstep(radius, radius * 0.5, d);
            vec3 sColor = settlementColor(sType);

            // In wealth mode, color dots by money
            if (u_display_mode == 6) {
                float sMoney = u_settlement_wealth[i].z;
                float wNorm = clamp(sMoney / 1000.0, 0.0, 1.0);
                sColor = mix(vec3(0.4, 0.25, 0.1), vec3(1.0, 0.85, 0.15), wNorm);
            }

            dotColor = sColor;
            dotAlpha = max(dotAlpha, edge);
        }
    }

)" R"(

    // ── ROADS ────────────────────────────────────────────────
    float roadAlpha = 0.0;
    for (int i = 0; i < u_road_count; i++) {
        vec2 rA = u_road_seg[i].xy;
        vec2 rB = u_road_seg[i].zw;
        float d = distToSegment(uv, rA, rB);
        float roadWidth = 0.0015;
        float road = smoothstep(roadWidth, roadWidth * 0.3, d);
        roadAlpha = max(roadAlpha, road);
    }
    // Draw roads (brown, semi-transparent behind settlements)
    vec3 roadColor = vec3(0.45, 0.35, 0.2);
    color = mix(color, roadColor, roadAlpha * 0.5);

    // Draw settlement dots on top
    color = mix(color, dotColor, dotAlpha);

    // ── OUTPUT ───────────────────────────────────────────────
    imageStore(outTex, px, vec4(color, 1.0));
}
)";
}

// ── River shader (Phase 1: rivers embedded in terrain gen, this is a stub) ──

std::string buildMedRiverShaderBody() {
    return R"(
void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;
    // Rivers are carved in terrain generation — this pass is a no-op for Phase 1
    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    imageStore(outTex, px, texture(u_terrain, uv));
}
)";
}

// ── Land Use shader (settlement-driven, mostly static) ──

std::string buildMedLandUseShaderBody() {
    return R"(
uniform sampler2D u_landuse_prev;

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;
    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);

    // Read previous state
    vec4 prev = texture(u_landuse_prev, uv);
    vec4 terr = texture(u_terrain, uv);
    float elev = terr.r;
    float soil = terr.g;
    float forest = terr.a;

    // Initialize on first tick: classify land use from terrain
    if (u_tick == 0) {
        float useType = 0.0; // wilderness
        if (elev <= 0.0) {
            useType = 0.0; // sea
        } else if (soil > 0.5 && forest < 0.6) {
            useType = 0.2; // arable field
        } else if (soil > 0.3 && soil <= 0.5) {
            useType = 0.4; // pasture
        } else if (forest > 0.5) {
            useType = 0.6; // managed forest
        }
        imageStore(outTex, px, vec4(useType, 0.0, 0.0, 0.0));
        return;
    }

    // After init: land use is mostly stable, updated by CPU settlement logic
    imageStore(outTex, px, prev);
}
)";
}
