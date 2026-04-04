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
    std::ostringstream s;
    s << R"(
uniform sampler2D u_weather;
uniform sampler2D u_agriculture;
uniform sampler2D u_land_use;
uniform sampler1D u_colormap;
uniform int   u_display_mode;  // 0=terrain,1=food,2=land_use,3=population,4=weather,5=trade_flow,6=wealth,7=feudal
uniform ivec2 u_resolution;

// 3D camera
uniform int   u_view3d;
uniform float u_cam_orbit;
uniform float u_cam_tilt;
uniform float u_cam_dist;
uniform float u_cam_height;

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
layout(std430, binding = 5) buffer FeudalBuf {
    vec4 u_settlement_feudal[]; // xy=position, z=lord_index, w=type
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

// ── Helper: distinct territory color from lord index ─────────
vec3 territoryColor(int lordIdx) {
    if (lordIdx < 0) return vec3(0.3, 0.3, 0.3); // free/unattached: grey
    float hue = fract(float(lordIdx) * 0.618033988749895);
    float sat = 0.5 + 0.3 * fract(float(lordIdx) * 0.377);
    float val = 0.6 + 0.2 * fract(float(lordIdx) * 0.721);
    float h = hue * 6.0;
    float c = val * sat;
    float x = c * (1.0 - abs(mod(h, 2.0) - 1.0));
    float m = val - c;
    vec3 rgb;
    if      (h < 1.0) rgb = vec3(c, x, 0.0);
    else if (h < 2.0) rgb = vec3(x, c, 0.0);
    else if (h < 3.0) rgb = vec3(0.0, c, x);
    else if (h < 4.0) rgb = vec3(0.0, x, c);
    else if (h < 5.0) rgb = vec3(x, 0.0, c);
    else              rgb = vec3(c, 0.0, x);
    return rgb + m;
}

)" R"(

// ── 3D terrain height helper ────────────────────────────────
float medTerrainHeight(vec2 tuv) {
    vec4 tv = texture(u_terrain, clamp(tuv, vec2(0.001), vec2(0.999)));
    return tv.r * 0.0003;
}

// ── Muted terrain base for overlay modes ────────────────────
vec3 mutedTerrainBase(float elev, float frst, float snw, vec2 uv) {
    vec3 lowC  = vec3(0.25, 0.28, 0.20);
    vec3 highC = vec3(0.30, 0.28, 0.22);
    vec3 pkC   = vec3(0.35, 0.33, 0.30);
    float b1 = smoothstep(0.0, 300.0, elev);
    float b2 = smoothstep(300.0, 700.0, elev);
    vec3 c = mix(lowC, highC, b1);
    c = mix(c, pkC, b2);
    c = mix(c, vec3(0.18, 0.22, 0.14), frst * 0.3);
    c = mix(c, vec3(0.50, 0.50, 0.52), snw * 0.4);
    // subtle noise grain
    c += (medHash(uv * 500.0) - 0.5) * 0.03;
    return c;
}

// ── Season helper: returns 0=winter,1=spring,2=summer,3=autumn blend weights ──
vec4 seasonWeights(int dayOfYear) {
    float d = float(dayOfYear);
    float wt_spring = smoothstep(40.0, 80.0, d) - smoothstep(150.0, 170.0, d);
    float wt_summer = smoothstep(140.0, 170.0, d) - smoothstep(250.0, 270.0, d);
    float wt_autumn = smoothstep(240.0, 270.0, d) - smoothstep(320.0, 340.0, d);
    float wt_winter = 1.0 - max(wt_spring, max(wt_summer, wt_autumn));
    return vec4(max(wt_spring, 0.0), max(wt_summer, 0.0),
                max(wt_autumn, 0.0), max(wt_winter, 0.0));
}

)" R"(

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    float aspect3 = float(u_resolution.x) / max(float(u_resolution.y), 1.0);

    // ── 3D RAY-MARCHED SCENIC VIEW ──────────────────────────
    if (u_view3d == 1 && u_display_mode == 0) {
        vec3 tgt = vec3(0.0, 0.05, 0.0);
        float cx = sin(u_cam_orbit) * cos(u_cam_tilt) * u_cam_dist;
        float cy = sin(u_cam_tilt) * u_cam_dist + u_cam_height;
        float cz = cos(u_cam_orbit) * cos(u_cam_tilt) * u_cam_dist;
        vec3 camPos = tgt + vec3(cx, cy, cz);

        vec3 fwd = normalize(tgt - camPos);
        vec3 rt = normalize(cross(fwd, vec3(0.0, 1.0, 0.0)));
        vec3 upv = cross(rt, fwd);

        float fov = 0.8;
        vec2 suv = vec2(float(px.x) / float(u_resolution.x) - 0.5,
                        float(px.y) / float(u_resolution.y) - 0.5);
        vec3 rd = normalize(fwd + rt * suv.x * aspect3 * fov + upv * suv.y * fov);

        vec3 col = vec3(0.0);
        bool hitT = false;
        vec2 hUV = vec2(0.0);
        float hDist = 0.0;

        float mt = 0.01;
        for (int i = 0; i < 128; i++) {
            vec3 p = camPos + rd * mt;
            vec2 tuv = p.xz + vec2(0.5);
            if (tuv.x < 0.0 || tuv.x > 1.0 || tuv.y < 0.0 || tuv.y > 1.0) {
                mt += 0.005;
                if (mt > 3.0) break;
                continue;
            }
            float th = medTerrainHeight(tuv);
            if (p.y < th) {
                float tLo = mt - 0.005;
                float tHi = mt;
                for (int r = 0; r < 8; r++) {
                    float tMd = (tLo + tHi) * 0.5;
                    vec3 pm = camPos + rd * tMd;
                    vec2 muv = pm.xz + vec2(0.5);
                    if (pm.y < medTerrainHeight(muv)) tHi = tMd;
                    else tLo = tMd;
                }
                hDist = (tLo + tHi) * 0.5;
                vec3 hp = camPos + rd * hDist;
                hUV = hp.xz + vec2(0.5);
                hitT = true;
                break;
            }
            float ss = max(0.002, (p.y - th) * 0.5);
            mt += ss;
            if (mt > 3.0) break;
        }

)" R"(

        if (hitT) {
            vec2 huv = clamp(hUV, vec2(0.001), vec2(0.999));
            vec4 tr3 = texture(u_terrain, huv);
            vec4 wt3 = texture(u_weather, huv);
            vec4 ag3 = texture(u_agriculture, huv);
            vec4 lu3 = texture(u_land_use, huv);

            float el3 = tr3.r;
            float fr3 = tr3.a;
            float sn3 = wt3.b;
            float lu = lu3.r;
            float gr3 = ag3.g;

            if (el3 < 1.0) {
                col = vec3(0.15, 0.25, 0.5);
            } else {
                vec3 low3 = vec3(0.3, 0.55, 0.2);
                vec3 hig3 = vec3(0.55, 0.4, 0.25);
                vec3 pk3  = vec3(0.6, 0.6, 0.55);
                float b1 = smoothstep(0.0, 300.0, el3);
                float b2 = smoothstep(300.0, 700.0, el3);
                col = mix(low3, hig3, b1);
                col = mix(col, pk3, b2);

                bool isFld = (lu > 0.15 && lu < 0.25);
                if (isFld) {
                    float st = sin(huv.x * 200.0) * 0.5 + 0.5;
                    st *= sin(huv.y * 150.0 + 1.5) * 0.5 + 0.5;
                    if (gr3 > 0.8) {
                        col = mix(col, vec3(0.85, 0.75, 0.3), 0.7 * st);
                    } else if (gr3 < 0.2) {
                        col = mix(col, vec3(0.4, 0.3, 0.15), 0.6);
                    } else {
                        col = mix(col, vec3(0.25, 0.5, 0.15), 0.5 * st);
                    }
                }
                if (lu > 0.35 && lu < 0.45) {
                    col = mix(col, vec3(0.35, 0.6, 0.25), 0.4);
                }
                col = mix(col, vec3(0.12, 0.3, 0.08), fr3 * 0.6);

)" R"(

                float eN3 = texture(u_terrain, huv + vec2(0.0, -1.0/float(u_grid_res))).r;
                float eS3 = texture(u_terrain, huv + vec2(0.0,  1.0/float(u_grid_res))).r;
                float eE3 = texture(u_terrain, huv + vec2( 1.0/float(u_grid_res), 0.0)).r;
                float eW3 = texture(u_terrain, huv + vec2(-1.0/float(u_grid_res), 0.0)).r;
                float av3 = (eN3 + eS3 + eE3 + eW3) * 0.25;
                float rv3 = smoothstep(0.0, 15.0, av3 - el3);
                col = mix(col, vec3(0.2, 0.4, 0.7), rv3 * 0.8);
                col = mix(col, vec3(0.95, 0.95, 1.0), sn3 * 0.9);
            }

            float ep3 = 1.0 / float(u_grid_res);
            float hL = medTerrainHeight(huv + vec2(-ep3, 0.0));
            float hR = medTerrainHeight(huv + vec2( ep3, 0.0));
            float hD = medTerrainHeight(huv + vec2(0.0, -ep3));
            float hU = medTerrainHeight(huv + vec2(0.0,  ep3));
            vec3 nm3 = normalize(vec3(hL - hR, 2.0 * ep3, hD - hU));

            float dr3 = 2.0 * 3.14159265 * float(u_day_of_year) / 365.0 - 1.5707963;
            float se3 = 0.4 + 0.3 * sin(dr3);
            vec3 sd3 = normalize(vec3(0.5, se3, 0.3));
            float df3 = max(dot(nm3, sd3), 0.0);
            col *= (0.35 + 0.65 * df3);

            for (int ri = 0; ri < u_road_count; ri++) {
                float dR = distToSegment(huv, u_road_seg[ri].xy, u_road_seg[ri].zw);
                col = mix(col, vec3(0.45, 0.35, 0.2),
                    smoothstep(0.002, 0.0006, dR) * 0.6);
            }
            for (int si = 0; si < u_settlement_count; si++) {
                vec2 sp = u_settlement_pos[si].xy;
                float dS = length(huv - sp);
                float sr = 0.004 + 0.001 * clamp(u_settlement_pos[si].w / 300.0, 0.5, 4.0);
                if (dS < sr) {
                    col = mix(col, settlementColor(u_settlement_pos[si].z),
                        smoothstep(sr, sr * 0.3, dS) * 0.8);
                }
            }
            col = mix(col, vec3(0.6, 0.65, 0.75), clamp(hDist / 2.0, 0.0, 1.0) * 0.5);
        } else {
            float sk = clamp(rd.y * 2.0 + 0.3, 0.0, 1.0);
            col = mix(vec3(0.6, 0.65, 0.75), vec3(0.35, 0.5, 0.8), sk);
        }
        imageStore(outTex, px, vec4(col, 1.0));
        return;
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── 2D VIEWS ─────────────────────────────────────────────
    // ══════════════════════════════════════════════════════════
    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);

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
    float wind      = weather.a;

    float eps = 1.0 / float(u_grid_res);
    vec4 sw = seasonWeights(u_day_of_year);
    float landUseType = land.r;

    vec3 color = vec3(0.0);

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── MODE 0: RICH TERRAIN MAP ─────────────────────────────
    // ══════════════════════════════════════════════════════════
    if (u_display_mode == 0) {
        if (elevation < 1.0) {
            // ── OCEAN with wave texture ──────────────────────
            // Depth gradient: darker in center, lighter near coast
            // Check distance to nearest land by sampling neighbors
            float landProx = 0.0;
            for (int dy = -3; dy <= 3; dy++) {
                for (int dx = -3; dx <= 3; dx++) {
                    vec2 smp = uv + vec2(float(dx), float(dy)) * eps * 2.0;
                    float se = texture(u_terrain, smp).r;
                    if (se >= 1.0) {
                        float dd = length(vec2(float(dx), float(dy)));
                        landProx = max(landProx, 1.0 - dd / 5.0);
                    }
                }
            }
            landProx = clamp(landProx, 0.0, 1.0);

            // Deep ocean base
            vec3 deepOcean = vec3(0.06, 0.12, 0.28);
            vec3 shallowOcean = vec3(0.12, 0.28, 0.48);
            vec3 coastWater = vec3(0.20, 0.40, 0.55);
            color = mix(deepOcean, shallowOcean, landProx * 0.6);
            color = mix(color, coastWater, landProx * landProx);

            // Subtle wave texture (animated)
            float wave1 = medNoise(uv * 80.0 + vec2(float(u_tick) * 0.02, 0.0));
            float wave2 = medNoise(uv * 120.0 + vec2(0.0, float(u_tick) * 0.015));
            float waves = wave1 * 0.5 + wave2 * 0.5;
            color += vec3(0.03, 0.06, 0.10) * (waves - 0.5) * 2.0;

            // Whitecap foam near coast
            float foam = medNoise(uv * 200.0 + float(u_tick) * 0.05);
            foam = smoothstep(0.6, 0.9, foam) * landProx * 0.4;
            color = mix(color, vec3(0.7, 0.75, 0.8), foam);

)" R"(

        } else {
            // ── LAND ─────────────────────────────────────────

            // ── Beach: thin sand strip at coastline (elev 1-10) ──
            float beachMask = smoothstep(1.0, 3.0, elevation) * (1.0 - smoothstep(8.0, 14.0, elevation));
            vec3 sandColor = vec3(0.82, 0.76, 0.55) + (medHash(uv * 300.0) - 0.5) * 0.06;

            // ── Base elevation coloring ──────────────────────
            vec3 lowlandBase = vec3(0.35, 0.55, 0.22);
            vec3 highlandBase = vec3(0.50, 0.38, 0.25);
            vec3 peakBase = vec3(0.55, 0.55, 0.50);
            float b1 = smoothstep(30.0, 300.0, elevation);
            float b2 = smoothstep(300.0, 650.0, elevation);
            vec3 elevColor = mix(lowlandBase, highlandBase, b1);
            elevColor = mix(elevColor, peakBase, b2);

            // Multi-scale noise for natural variation
            float terrNoise = medFbm(uv * 25.0, 4) * 0.12 - 0.06;
            elevColor += terrNoise;

            // ── Highland: rock texture + heather purple tint ─
            float highlandMask = smoothstep(250.0, 400.0, elevation);
            vec3 rockTex = vec3(0.42, 0.38, 0.32) + medFbm(uv * 60.0, 4) * 0.15;
            vec3 heather = vec3(0.45, 0.28, 0.42);
            float heatherNoise = medNoise(uv * 40.0 + 3.7);
            rockTex = mix(rockTex, heather, heatherNoise * 0.3);
            elevColor = mix(elevColor, rockTex, highlandMask);

            // ── Peaks: grey rock + snow above 500m ───────────
            float peakMask = smoothstep(500.0, 650.0, elevation);
            vec3 greyRock = vec3(0.50, 0.48, 0.45) + medFbm(uv * 80.0, 3) * 0.1;
            vec3 peakSnow = vec3(0.92, 0.93, 0.96);
            float snowLine = smoothstep(500.0, 600.0, elevation);
            greyRock = mix(greyRock, peakSnow, snowLine * 0.7);
            elevColor = mix(elevColor, greyRock, peakMask);

)" R"(

            // ── Determine land-use-specific coloring ─────────
            vec3 landColor = elevColor;
            bool isField = (landUseType > 0.15 && landUseType < 0.25);
            bool isPasture = (landUseType > 0.35 && landUseType < 0.45);
            bool isForestLU = (landUseType > 0.55 && landUseType < 0.65);

            if (isField && elevation < 250.0) {
                // ── Lowland fields: strip farming with seasonal color ──
                // Sinusoidal strip pattern (ridge-and-furrow)
                float stripAngle = medHash(floor(uv * 20.0)) * 0.5;
                float stripPattern = sin((uv.x * cos(stripAngle) + uv.y * sin(stripAngle)) * 350.0);
                stripPattern = stripPattern * 0.5 + 0.5;
                float furrow = smoothstep(0.3, 0.5, stripPattern);

                // Seasonal colors
                // Spring: bright green
                vec3 springField = mix(vec3(0.28, 0.52, 0.18), vec3(0.38, 0.62, 0.22), furrow);
                // Summer: golden wheat + some green barley
                vec3 summerWheat = mix(vec3(0.78, 0.68, 0.28), vec3(0.85, 0.75, 0.32), furrow);
                vec3 summerBarley = mix(vec3(0.40, 0.55, 0.25), vec3(0.50, 0.62, 0.30), furrow);
                float barleyMix = step(0.65, medHash(floor(uv * 15.0)));
                vec3 summerField = mix(summerWheat, summerBarley, barleyMix);
                // Autumn: brown ploughed + some golden harvest
                vec3 autumnPlough = mix(vec3(0.38, 0.28, 0.15), vec3(0.45, 0.32, 0.18), furrow);
                vec3 autumnHarv = mix(vec3(0.72, 0.60, 0.25), vec3(0.65, 0.55, 0.22), furrow);
                float harvMix = step(0.7, medHash(floor(uv * 12.0) + 5.0));
                vec3 autumnField = mix(autumnPlough, autumnHarv, harvMix);
                // Winter: snow/frost or brown mud
                vec3 winterMud = mix(vec3(0.30, 0.25, 0.18), vec3(0.35, 0.28, 0.20), furrow);
                vec3 winterSnow = mix(vec3(0.80, 0.82, 0.85), vec3(0.85, 0.87, 0.90), furrow);
                vec3 winterField = mix(winterMud, winterSnow, snow * 0.8);

                landColor = springField * sw.x + summerField * sw.y
                          + autumnField * sw.z + winterField * sw.w;

                // Add fine soil texture
                landColor += (medHash(uv * 500.0) - 0.5) * 0.04;

)" R"(

            } else if (isPasture && elevation < 300.0) {
                // ── Pasture: soft green with sheep-dot texture ──
                vec3 pastureGreen = vec3(0.32, 0.52, 0.22) + medFbm(uv * 30.0, 3) * 0.08;
                // Seasonal tint
                pastureGreen = mix(pastureGreen, vec3(0.45, 0.55, 0.30), sw.y * 0.3); // summer brighter
                pastureGreen = mix(pastureGreen, vec3(0.35, 0.40, 0.22), sw.z * 0.3); // autumn duller
                pastureGreen = mix(pastureGreen, vec3(0.40, 0.42, 0.35), sw.w * snow * 0.5); // winter

                // Sheep dots: tiny white noise spots
                float sheepNoise = medHash(floor(uv * 400.0));
                float sheepSpot = step(0.985, sheepNoise);
                pastureGreen = mix(pastureGreen, vec3(0.88, 0.86, 0.82), sheepSpot * 0.7);

                landColor = pastureGreen;

            } else if ((isForestLU || forest > 0.4) && elevation < 500.0) {
                // ── Forest: dark green with tree-crown noise ────
                vec3 forestDark = vec3(0.08, 0.22, 0.06);
                vec3 forestMid = vec3(0.12, 0.30, 0.08);
                vec3 forestLight = vec3(0.22, 0.40, 0.15);

                // Tree crown texture using multi-scale noise
                float crownNoise = medFbm(uv * 60.0, 4);
                float crownDetail = medNoise(uv * 150.0);
                vec3 forestCol = mix(forestDark, forestMid, crownNoise);
                forestCol = mix(forestCol, forestLight, crownDetail * 0.3);

                // Lighter at forest edges (lower forest density)
                float edgeFade = smoothstep(0.3, 0.7, forest);
                forestCol = mix(elevColor, forestCol, edgeFade * 0.85);

                // Seasonal variation
                forestCol = mix(forestCol, forestCol * vec3(1.1, 1.15, 0.9), sw.x * 0.3);
                forestCol = mix(forestCol, forestCol * vec3(0.9, 0.85, 0.6), sw.z * 0.4);
                forestCol = mix(forestCol, vec3(0.35, 0.35, 0.30), sw.w * snow * 0.6);

                landColor = forestCol;
            }

)" R"(

            // Apply beach
            landColor = mix(landColor, sandColor, beachMask * 0.85);

            // ── Rivers: blue with slight glow ────────────────
            float elevN = texture(u_terrain, uv + vec2(0.0, -eps)).r;
            float elevS = texture(u_terrain, uv + vec2(0.0,  eps)).r;
            float elevE = texture(u_terrain, uv + vec2( eps, 0.0)).r;
            float elevW = texture(u_terrain, uv + vec2(-eps, 0.0)).r;
            float avgNb = (elevN + elevS + elevE + elevW) * 0.25;
            float riverInd = smoothstep(0.0, 12.0, avgNb - elevation);

            // Check wider neighborhood for river convergence (wider rivers)
            float elevN2 = texture(u_terrain, uv + vec2(0.0, -eps * 3.0)).r;
            float elevS2 = texture(u_terrain, uv + vec2(0.0,  eps * 3.0)).r;
            float elevE2 = texture(u_terrain, uv + vec2( eps * 3.0, 0.0)).r;
            float elevW2 = texture(u_terrain, uv + vec2(-eps * 3.0, 0.0)).r;
            float avgNb2 = (elevN2 + elevS2 + elevE2 + elevW2) * 0.25;
            float riverWide = smoothstep(0.0, 20.0, avgNb2 - elevation);
            float riverTotal = max(riverInd, riverWide * 0.6);

            // River color with glow
            vec3 riverColor = vec3(0.15, 0.35, 0.65);
            vec3 riverGlow = vec3(0.25, 0.45, 0.75);
            float riverGlowMask = smoothstep(0.1, 0.5, riverTotal);
            landColor = mix(landColor, riverGlow, riverGlowMask * 0.2); // outer glow
            landColor = mix(landColor, riverColor, riverTotal * 0.85);  // river core

            // ── Snow overlay ─────────────────────────────────
            landColor = mix(landColor, vec3(0.93, 0.94, 0.97), snow * 0.85);

            // ── Subtle hillshade ─────────────────────────────
            float shadeDx = elevE - elevW;
            float shadeDy = elevS - elevN;
            vec3 norm2d = normalize(vec3(-shadeDx, 2.0 * eps * 200.0, -shadeDy));
            vec3 sunDir = normalize(vec3(0.5, 0.8, 0.3));
            float shade = max(dot(norm2d, sunDir), 0.0);
            landColor *= (0.55 + 0.45 * shade);

            color = landColor;
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── MODE 1: FOOD PRODUCTION (enhanced) ───────────────────
    // ══════════════════════════════════════════════════════════
    if (u_display_mode == 1) {
        if (elevation < 1.0) {
            color = vec3(0.06, 0.10, 0.22);
        } else {
            // Muted terrain underneath
            color = mutedTerrainBase(elevation, forest, snow, uv);

            float yield_ = agri.b;
            float growth = agri.g;
            bool isField = (landUseType > 0.15 && landUseType < 0.25);

            if (isField) {
                // Surplus/deficit indicator
                float surplus = yield_ * growth;
                float deficit = 1.0 - surplus;

                // Green glow for surplus, red for deficit
                vec3 surplusColor = vec3(0.15, 0.65, 0.10);
                vec3 deficitColor = vec3(0.70, 0.12, 0.08);
                vec3 fieldColor = mix(deficitColor, surplusColor, surplus);

                // Strip pattern for field visibility
                float strip = sin(uv.x * 250.0 + uv.y * 50.0) * 0.5 + 0.5;
                fieldColor *= (0.85 + 0.15 * strip);

                color = mix(color, fieldColor, 0.75);

                // Golden sparkles near high-yield areas
                if (surplus > 0.6) {
                    float sparkle = medHash(floor(uv * 600.0) + float(u_tick) * 0.3);
                    float sparkMask = step(0.92, sparkle);
                    color = mix(color, vec3(1.0, 0.90, 0.35), sparkMask * 0.8 * surplus);
                }

                // Famine: dark red pulsing
                if (surplus < 0.15) {
                    float pulse = 0.5 + 0.5 * sin(float(u_tick) * 0.15);
                    color = mix(color, vec3(0.45, 0.02, 0.02), pulse * 0.6 * deficit);
                }
            }
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── MODE 2: LAND USE (textured) ──────────────────────────
    // ══════════════════════════════════════════════════════════
    if (u_display_mode == 2) {
        if (elevation < 1.0) {
            color = vec3(0.06, 0.10, 0.22);
        } else {
            float use = landUseType;
            float tex1 = medFbm(uv * 40.0, 3);
            float tex2 = medNoise(uv * 100.0);

            if (use < 0.1) {
                // Wilderness: dark green-brown with organic noise
                vec3 wildBase = vec3(0.18, 0.22, 0.12);
                wildBase += (tex1 - 0.5) * 0.08;
                color = wildBase;
            } else if (use < 0.3) {
                // Field: gold with visible strip pattern
                float strip = sin(uv.x * 300.0 + uv.y * 80.0) * 0.5 + 0.5;
                vec3 fieldBase = vec3(0.78, 0.68, 0.25);
                vec3 furrowC = vec3(0.55, 0.45, 0.18);
                color = mix(furrowC, fieldBase, strip);
                color += (tex2 - 0.5) * 0.06;
            } else if (use < 0.5) {
                // Pasture: green with gentle variation
                vec3 pastBase = vec3(0.30, 0.55, 0.20);
                pastBase += (tex1 - 0.5) * 0.10;
                // Sheep dots
                float sheep = step(0.988, medHash(floor(uv * 350.0)));
                color = mix(pastBase, vec3(0.85, 0.83, 0.78), sheep * 0.6);
            } else if (use < 0.7) {
                // Managed forest: dark green with tree crown texture
                float crown = medFbm(uv * 55.0, 4);
                vec3 fBase = vec3(0.08, 0.20, 0.06);
                vec3 fLight = vec3(0.15, 0.32, 0.10);
                color = mix(fBase, fLight, crown);
                color += tex2 * 0.04;
            } else if (use < 0.9) {
                // Town: brown with structure noise
                vec3 townBase = vec3(0.48, 0.34, 0.20);
                float struct_ = medNoise(uv * 200.0);
                color = townBase + (struct_ - 0.5) * 0.10;
            } else {
                // Road: grey-brown
                vec3 roadBase = vec3(0.42, 0.38, 0.32);
                roadBase += (tex2 - 0.5) * 0.05;
                color = roadBase;
            }
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── MODE 3: POPULATION (enhanced) ────────────────────────
    // ══════════════════════════════════════════════════════════
    if (u_display_mode == 3) {
        if (elevation < 1.0) {
            color = vec3(0.06, 0.10, 0.22);
        } else {
            // Muted terrain base
            color = mutedTerrainBase(elevation, forest, snow, uv);
        }

        // Warm glowing circles + smoke from settlements
        for (int si = 0; si < u_settlement_count; si++) {
            vec2 sp = u_settlement_pos[si].xy;
            float sPop = u_settlement_pos[si].w;
            float d = length(uv - sp);

            // Glow radius proportional to population
            float glowRad = 0.01 + 0.02 * clamp(sPop / 500.0, 0.0, 3.0);
            float glow = smoothstep(glowRad, glowRad * 0.1, d);

            // Warm glow color
            vec3 warmGlow = vec3(0.85, 0.55, 0.15);
            color = mix(color, warmGlow, glow * 0.35);

            // Smoke wisps: animated noise rising from settlement
            vec2 smokeUV = uv - sp;
            // Smoke rises upward (negative y in UV space = up on screen)
            smokeUV.y += float(u_tick) * 0.0008;
            float smokeNoise = medNoise(smokeUV * 300.0 + float(u_tick) * 0.02);
            float smokeMask = smoothstep(glowRad * 0.5, 0.0, d);
            // Only above the settlement (negative y direction)
            float aboveMask = smoothstep(0.0, -glowRad * 2.0, uv.y - sp.y);
            float smoke = smokeNoise * smokeMask * aboveMask * 0.3;
            color = mix(color, vec3(0.55, 0.52, 0.50), smoke);
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── MODE 4: WEATHER (enhanced with wind + rain) ──────────
    // ══════════════════════════════════════════════════════════
    if (u_display_mode == 4) {
        if (elevation < 1.0) {
            color = vec3(0.06, 0.10, 0.22);
        } else {
            // Smooth temperature gradient
            float tNorm = clamp((temp + 10.0) / 35.0, 0.0, 1.0);
            vec3 cold   = vec3(0.15, 0.22, 0.72);
            vec3 cool   = vec3(0.22, 0.52, 0.62);
            vec3 mild   = vec3(0.32, 0.62, 0.28);
            vec3 warm   = vec3(0.72, 0.62, 0.18);
            vec3 hot    = vec3(0.85, 0.25, 0.08);
            // Smooth 5-point gradient
            float s1 = smoothstep(0.0, 0.25, tNorm);
            float s2 = smoothstep(0.25, 0.50, tNorm);
            float s3 = smoothstep(0.50, 0.75, tNorm);
            float s4 = smoothstep(0.75, 1.00, tNorm);
            color = mix(cold, cool, s1);
            color = mix(color, mild, s2);
            color = mix(color, warm, s3);
            color = mix(color, hot, s4);

            // Subtle terrain shadow underneath
            float terrShadow = 0.85 + 0.15 * smoothstep(0.0, 400.0, elevation);
            color *= terrShadow;

            // ── Rain streaks in rainy areas ──────────────────
            if (rain > 1.5) {
                float rainIntensity = smoothstep(1.5, 4.0, rain);
                // Animated diagonal rain streaks
                float rainStreak = medNoise(vec2(uv.x * 200.0 + float(u_tick) * 0.8,
                                                  uv.y * 400.0 + float(u_tick) * 2.5));
                rainStreak = smoothstep(0.55, 0.75, rainStreak);
                vec3 rainColor = vec3(0.35, 0.45, 0.70);
                color = mix(color, rainColor, rainStreak * rainIntensity * 0.4);
            }

            // ── Snow accumulation overlay ────────────────────
            color = mix(color, vec3(0.92, 0.93, 0.97), snow * 0.75);

)" R"(

            // ── Wind direction arrows (grid every ~32 pixels) ──
            float gridSpacing = 32.0 / float(u_grid_res);
            vec2 gridCell = floor(uv / gridSpacing + 0.5) * gridSpacing;
            vec2 cellOffset = uv - gridCell;

            // Only draw if within arrow region
            float arrowSize = gridSpacing * 0.35;
            if (abs(cellOffset.x) < arrowSize && abs(cellOffset.y) < arrowSize) {
                // Sample wind at grid center
                vec4 gridWeather = texture(u_weather, gridCell);
                float gWind = gridWeather.a;
                float gTemp = gridWeather.r;

                // Prevailing westerly with noise deviation
                float windAngle = 3.14159 * 0.0;  // base: eastward
                float windDev = (medNoise(gridCell * 15.0 + float(u_tick) * 0.005) - 0.5) * 1.5;
                windAngle += windDev;

                // Arrow as rotated coordinate check
                float ca = cos(windAngle);
                float sa = sin(windAngle);
                vec2 rotOff = vec2(cellOffset.x * ca + cellOffset.y * sa,
                                  -cellOffset.x * sa + cellOffset.y * ca);

                // Arrow shaft
                float shaftLen = arrowSize * 0.8 * gWind;
                float shaftW = arrowSize * 0.06;
                float shaft = step(abs(rotOff.y), shaftW) * step(-shaftLen * 0.3, rotOff.x)
                            * step(rotOff.x, shaftLen * 0.7);

                // Arrow head
                float headX = rotOff.x - shaftLen * 0.5;
                float headW = arrowSize * 0.2 * (1.0 - smoothstep(0.0, arrowSize * 0.3, headX));
                float head = step(abs(rotOff.y), headW) * step(0.0, headX)
                           * step(headX, arrowSize * 0.3);

                float arrow = max(shaft, head);
                if (arrow > 0.0) {
                    vec3 arrowCol = vec3(0.90, 0.90, 0.95);
                    color = mix(color, arrowCol, arrow * 0.6 * gWind);
                }
            }
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── MODE 5: TRADE FLOW (enhanced parchment + flowing dots)
    // ══════════════════════════════════════════════════════════
    if (u_display_mode == 5) {
        if (elevation < 1.0) {
            color = vec3(0.04, 0.06, 0.12);
        } else {
            // Dark parchment background with texture
            vec3 parchment = vec3(0.14, 0.12, 0.09);
            float parchTex = medFbm(uv * 30.0, 3);
            parchment += (parchTex - 0.5) * 0.04;
            // Faint terrain contours
            float contour = fract(elevation / 50.0);
            contour = smoothstep(0.0, 0.05, contour) * smoothstep(0.1, 0.05, contour);
            parchment += contour * 0.06;
            color = parchment;
        }

        // Glow at market town nodes
        for (int si = 0; si < u_settlement_count; si++) {
            float sType = u_settlement_pos[si].z;
            int st = int(sType + 0.5);
            if (st == 1 || st == 2 || st == 3) { // market, city, port
                vec2 sp = u_settlement_pos[si].xy;
                float d = length(uv - sp);
                float nodeGlow = smoothstep(0.02, 0.003, d);
                vec3 glowCol = vec3(0.90, 0.70, 0.20);
                color = mix(color, glowCol, nodeGlow * 0.5);
            }
        }

        // Draw animated flowing dots along trade segments
        for (int i = 0; i < u_trade_count; i++) {
            vec2 tA = u_trade_seg[i].xy;
            vec2 tB = u_trade_seg[i].zw;
            float vol = u_trade_info[i].x;
            float dir = u_trade_info[i].y;

            if (dir < 0.0) {
                vec2 tmp = tA; tA = tB; tB = tmp;
            }

            vec2 ab = tB - tA;
            float len2 = dot(ab, ab);
            if (len2 < 0.000001) continue;
            float t = clamp(dot(uv - tA, ab) / len2, 0.0, 1.0);
            vec2 proj = tA + t * ab;
            float d = length(uv - proj);

            float width = 0.002 + 0.001 * clamp(vol / 50.0, 0.0, 3.0);

)" R"(

            if (d < width * 1.5) {
                float segLen = sqrt(len2);
                float edge = smoothstep(width, width * 0.2, d);

                // Flowing dots: discrete dots moving along the route
                float dotSpacing = 0.02;
                float animPhase = t * segLen - float(u_tick) * 0.003;
                float dotPattern = fract(animPhase / dotSpacing);
                float dotPulse = smoothstep(0.3, 0.5, dotPattern) * (1.0 - smoothstep(0.5, 0.7, dotPattern));

                // Color by trade good type (use hash of segment endpoints)
                float goodType = medHash(tA * 100.0 + tB * 50.0);
                vec3 tradeCol;
                if (goodType < 0.25) {
                    tradeCol = vec3(0.85, 0.75, 0.20); // grain: gold
                } else if (goodType < 0.50) {
                    tradeCol = vec3(0.70, 0.35, 0.15); // wool: russet
                } else if (goodType < 0.75) {
                    tradeCol = vec3(0.50, 0.55, 0.65); // metal: silver-blue
                } else {
                    tradeCol = vec3(0.55, 0.25, 0.55); // cloth: purple
                }

                float brightness = clamp(vol / 30.0, 0.1, 1.0);

                // Outer glow of route
                float outerGlow = smoothstep(width * 1.5, width * 0.5, d);
                color = mix(color, tradeCol * 0.3, outerGlow * brightness * 0.3);

                // Flowing dots
                color = mix(color, tradeCol * (0.6 + 0.4 * dotPulse),
                           edge * brightness * (0.4 + 0.6 * dotPulse));
            }
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── MODE 6: WEALTH (enhanced with gold glow + coin piles)
    // ══════════════════════════════════════════════════════════
    if (u_display_mode == 6) {
        if (elevation < 1.0) {
            color = vec3(0.04, 0.06, 0.12);
        } else {
            // Interpolate wealth between settlements
            float totalWeight = 0.0;
            float weightedWealth = 0.0;

            for (int i = 0; i < u_settlement_count; i++) {
                vec2 sPos = u_settlement_wealth[i].xy;
                float sMoney = u_settlement_wealth[i].z;
                float d = length(uv - sPos);
                float w = 1.0 / (d * d * 2000.0 + 0.1);
                totalWeight += w;
                weightedWealth += w * sMoney;
            }

            float avgWealth = (totalWeight > 0.0) ? weightedWealth / totalWeight : 0.0;
            float wealthNorm = clamp(avgWealth / 500.0, 0.0, 1.0);

            // Poor areas: grey-brown, rich: warm gold
            vec3 poor = vec3(0.22, 0.18, 0.14);
            vec3 moderate = vec3(0.50, 0.40, 0.18);
            vec3 rich = vec3(0.85, 0.72, 0.18);

            float s1 = smoothstep(0.0, 0.4, wealthNorm);
            float s2 = smoothstep(0.4, 0.8, wealthNorm);
            color = mix(poor, moderate, s1);
            color = mix(color, rich, s2);

            // Coin pile sparkle effect near wealthy areas
            if (wealthNorm > 0.3) {
                float coinNoise = medHash(floor(uv * 400.0) + floor(float(u_tick) * 0.1));
                float coinSparkle = step(0.96 - wealthNorm * 0.15, coinNoise);
                color = mix(color, vec3(1.0, 0.92, 0.45), coinSparkle * wealthNorm * 0.6);
            }

            // Texture variation
            color += (medFbm(uv * 35.0, 3) - 0.5) * 0.06;
        }

        // Gold glow around rich settlements
        for (int si = 0; si < u_settlement_count; si++) {
            vec2 sp = u_settlement_wealth[si].xy;
            float sMoney = u_settlement_wealth[si].z;
            float wNorm = clamp(sMoney / 800.0, 0.0, 1.0);
            float d = length(uv - sp);
            float glowRad = 0.008 + 0.015 * wNorm;
            float glow = smoothstep(glowRad, glowRad * 0.1, d);
            vec3 goldGlow = vec3(0.95, 0.82, 0.20) * (0.8 + 0.2 * sin(float(u_tick) * 0.05));
            color = mix(color, goldGlow, glow * wNorm * 0.5);
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── MODE 7: FEUDAL TERRITORIES ───────────────────────────
    // ══════════════════════════════════════════════════════════
    if (u_display_mode == 7) {
        if (elevation < 1.0) {
            color = vec3(0.05, 0.08, 0.15);
        } else {
            float minDist = 999.0;
            int nearestLord = -1;
            int nearestType = 0;

            for (int i = 0; i < u_settlement_count; i++) {
                vec2 sPos = u_settlement_feudal[i].xy;
                float d = length(uv - sPos);
                if (d < minDist) {
                    minDist = d;
                    int lordIdx = int(u_settlement_feudal[i].z + 0.5);
                    int sType = int(u_settlement_feudal[i].w + 0.5);
                    if (lordIdx < 0 && sType >= 1) {
                        nearestLord = i;
                    } else {
                        nearestLord = lordIdx;
                    }
                    nearestType = sType;
                }
            }

            vec3 tColor = territoryColor(nearestLord);
            float fade = smoothstep(0.12, 0.02, minDist);
            color = mix(vec3(0.2, 0.2, 0.18), tColor, fade * 0.7);
        }

        // Feudal connection lines
        for (int i = 0; i < u_settlement_count; i++) {
            int lordIdx = int(u_settlement_feudal[i].z + 0.5);
            if (lordIdx < 0 || lordIdx >= u_settlement_count) continue;

            vec2 vassalPos = u_settlement_feudal[i].xy;
            vec2 lordPos = u_settlement_feudal[lordIdx].xy;

            float d = distToSegment(uv, vassalPos, lordPos);
            float lineWidth = 0.0012;
            float line = smoothstep(lineWidth, lineWidth * 0.3, d);

            if (line > 0.0) {
                vec3 lineColor = territoryColor(lordIdx) * 0.8;
                color = mix(color, lineColor, line * 0.4);
            }
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── SETTLEMENT RENDERING (all modes) ─────────────────────
    // ══════════════════════════════════════════════════════════
    float dotAlpha = 0.0;
    vec3 dotColor = vec3(1.0);

    for (int i = 0; i < u_settlement_count; i++) {
        vec2 sPos = u_settlement_pos[i].xy;
        float sType = u_settlement_pos[i].z;
        float sPop  = u_settlement_pos[i].w;
        int st = int(sType + 0.5);

        // Base radius by population
        float baseRadius = 0.003;
        float popScale = 0.001 * clamp(sPop / 500.0, 0.5, 5.0);
        float radius = baseRadius + popScale;

        if (u_display_mode == 3) radius *= 2.0;
        if (u_display_mode == 7) {
            int lordIdx = int(u_settlement_feudal[i].z + 0.5);
            if (lordIdx < 0 && st >= 1) radius *= 2.5;
        }

        float d = length(uv - sPos);
        if (d >= radius * 1.5) continue;

        vec2 localUV = (uv - sPos) / radius;
        float edge = smoothstep(radius, radius * 0.4, d);
        vec3 sColor = settlementColor(sType);

)" R"(

        // ── Settlement shape by type (Mode 0 special rendering) ──
        if (u_display_mode == 0) {
            if (st == 0) {
                // Village: small brown dots (cluster of 3-4 tiny dots)
                float dotMask = 0.0;
                for (int dd = 0; dd < 4; dd++) {
                    vec2 off = vec2(medHash1(float(i * 4 + dd) * 7.1) - 0.5,
                                    medHash1(float(i * 4 + dd) * 13.3) - 0.5) * 0.6;
                    float dd2 = length(localUV - off);
                    dotMask = max(dotMask, smoothstep(0.4, 0.15, dd2));
                }
                edge = dotMask;
                sColor = vec3(0.55, 0.38, 0.20);
            } else if (st == 1) {
                // Market town: larger square shape
                vec2 absL = abs(localUV);
                float sq = max(absL.x, absL.y);
                edge = smoothstep(0.7, 0.4, sq);
                sColor = vec3(0.75, 0.62, 0.22);
            } else if (st == 2) {
                // City: walled circle with cross
                float circle = smoothstep(0.85, 0.65, length(localUV));
                float wall = smoothstep(0.9, 0.8, length(localUV))
                           - smoothstep(0.8, 0.7, length(localUV));
                float cross_ = step(abs(localUV.x), 0.08) * step(abs(localUV.y), 0.35);
                cross_ += step(abs(localUV.y), 0.08) * step(abs(localUV.x), 0.35);
                cross_ = min(cross_, 1.0);
                edge = max(circle, wall * 0.8);
                sColor = mix(vec3(0.82, 0.78, 0.70), vec3(0.90, 0.88, 0.50), cross_ * 0.6);
            } else if (st == 3) {
                // Port: circle with anchor shape
                float circle = smoothstep(0.85, 0.55, length(localUV));
                // Simplified anchor: vertical line + horizontal bar + curve
                float anchorV = step(abs(localUV.x), 0.08) * step(-0.4, localUV.y) * step(localUV.y, 0.3);
                float anchorH = step(abs(localUV.y + 0.15), 0.08) * step(abs(localUV.x), 0.35);
                float anchor = min(anchorV + anchorH, 1.0);
                edge = max(circle * 0.7, anchor * 0.9);
                sColor = mix(vec3(0.25, 0.42, 0.75), vec3(0.85, 0.85, 0.90), anchor * 0.5);
            } else if (st == 4) {
                // Mine: pickaxe shape (X cross)
                float pick1 = step(abs(localUV.x - localUV.y), 0.12) * step(length(localUV), 0.7);
                float pick2 = step(abs(localUV.x + localUV.y), 0.12) * step(length(localUV), 0.7);
                float pick = min(pick1 + pick2, 1.0);
                edge = max(smoothstep(0.7, 0.4, length(localUV)) * 0.5, pick * 0.8);
                sColor = vec3(0.55, 0.50, 0.45);
            }
        }

)" R"(

        // Override colors for wealth/feudal modes
        if (u_display_mode == 6) {
            float sMoney = u_settlement_wealth[i].z;
            float wNorm = clamp(sMoney / 1000.0, 0.0, 1.0);
            sColor = mix(vec3(0.4, 0.25, 0.1), vec3(1.0, 0.85, 0.15), wNorm);
        }
        if (u_display_mode == 7) {
            int lordIdx = int(u_settlement_feudal[i].z + 0.5);
            if (lordIdx < 0 && st >= 1) {
                sColor = vec3(1.0, 1.0, 1.0);
            } else {
                sColor = territoryColor(lordIdx);
            }
        }

        if (edge > dotAlpha) {
            dotColor = sColor;
            dotAlpha = edge;
        }
    }

)" R"(

    // ══════════════════════════════════════════════════════════
    // ── ROADS (all modes) ────────────────────────────────────
    // ══════════════════════════════════════════════════════════
    float roadAlpha = 0.0;
    for (int i = 0; i < u_road_count; i++) {
        vec2 rA = u_road_seg[i].xy;
        vec2 rB = u_road_seg[i].zw;
        float d = distToSegment(uv, rA, rB);

        // Road width varies: thin track (0.2 quality) to wide road (0.8)
        // Encode quality as segment length proxy for now
        float segLen = length(rB - rA);
        float quality = clamp(segLen * 10.0, 0.2, 0.8);
        float roadWidth = 0.0008 + 0.0015 * quality;

        float road = smoothstep(roadWidth, roadWidth * 0.2, d);
        roadAlpha = max(roadAlpha, road);
    }

    // Road rendering: brown path
    vec3 roadColor = vec3(0.42, 0.35, 0.22);
    if (u_display_mode == 0) {
        // Terrain mode: roads have slight texture
        roadColor += (medHash(uv * 800.0) - 0.5) * 0.04;
    }
    color = mix(color, roadColor, roadAlpha * 0.55);

    // Settlement dots on top
    color = mix(color, dotColor, dotAlpha);

    // ── OUTPUT ───────────────────────────────────────────────
    imageStore(outTex, px, vec4(color, 1.0));
}
)";
    return s.str();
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
