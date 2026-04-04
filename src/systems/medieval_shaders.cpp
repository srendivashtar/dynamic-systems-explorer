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
    // Generate distinct colors using golden ratio hue spacing
    float hue = fract(float(lordIdx) * 0.618033988749895);
    float sat = 0.5 + 0.3 * fract(float(lordIdx) * 0.377);
    float val = 0.6 + 0.2 * fract(float(lordIdx) * 0.721);
    // HSV to RGB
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

    // ── 2D VIEWS ────────────────────────────────────────────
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

    // ── MODE 7: FEUDAL TERRITORIES ──────────────────────────────
    if (u_display_mode == 7) {
        if (elevation < 1.0) {
            color = vec3(0.05, 0.08, 0.15);
        } else {
            // Find the nearest settlement and use its lord's territory color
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
                    // If this is a lord itself (lord == -1 and type >= 1), use own index
                    if (lordIdx < 0 && sType >= 1) {
                        nearestLord = i;
                    } else {
                        nearestLord = lordIdx;
                    }
                    nearestType = sType;
                }
            }

            vec3 tColor = territoryColor(nearestLord);
            // Fade with distance for softer boundaries
            float fade = smoothstep(0.12, 0.02, minDist);
            color = mix(vec3(0.2, 0.2, 0.18), tColor, fade * 0.7);
        }

        // Draw feudal connection lines (vassal to lord)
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

        // In feudal mode, make lord settlements larger
        if (u_display_mode == 7) {
            int lordIdx = int(u_settlement_feudal[i].z + 0.5);
            int sTypeI = int(sType + 0.5);
            // Lords are settlements with lord==-1 and type>=1
            if (lordIdx < 0 && sTypeI >= 1) {
                radius *= 2.5;
            }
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

            // In feudal mode, color by territory
            if (u_display_mode == 7) {
                int lordIdx = int(u_settlement_feudal[i].z + 0.5);
                int sTypeI = int(sType + 0.5);
                if (lordIdx < 0 && sTypeI >= 1) {
                    sColor = vec3(1.0, 1.0, 1.0); // lord: white
                } else {
                    sColor = territoryColor(lordIdx);
                }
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
