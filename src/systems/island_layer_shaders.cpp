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

// ── Terrain generation shader ─────────────────────────────────

std::string buildTerrainShaderBody() {
    return R"(
uniform int u_seed;
uniform float u_island_radius;
uniform int u_peak_count;
uniform float u_peak_height;
uniform float u_reef_width;
uniform float u_bay_depth;

// ── Noise functions ───────────────────────────────────────────

float hash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float hash1(float p) {
    return fract(sin(p * 127.1) * 43758.5453);
}

float noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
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

// Ridged noise — creates mountain ridges and volcanic features
float ridgedNoise(vec2 p, int octaves) {
    float value = 0.0;
    float amplitude = 0.6;
    float frequency = 1.0;
    float prev = 1.0;
    for (int i = 0; i < octaves; i++) {
        float n = 1.0 - abs(noise(p * frequency) * 2.0 - 1.0);
        n = n * n * prev; // sharpen ridges
        value += n * amplitude;
        prev = n;
        frequency *= 2.2;
        amplitude *= 0.5;
    }
    return value;
}

// Warped noise — domain distortion for organic shapes
float warpedFbm(vec2 p, int octaves, float warpStrength) {
    vec2 q = vec2(fbm(p + vec2(0.0, 0.0), 4), fbm(p + vec2(5.2, 1.3), 4));
    return fbm(p + warpStrength * q, octaves);
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    vec2 center = vec2(0.5);
    float dist = length(uv - center);
    float angle = atan(uv.y - center.y, uv.x - center.x);
    float seedF = float(u_seed);

    // ── IRREGULAR COASTLINE ───────────────────────────────────
    // Angular variation makes the island non-circular
    float coastNoise = 0.0;
    // Low-frequency lobes (2-5 major peninsulas/bays)
    for (int i = 0; i < 5; i++) {
        float freq = float(i + 2);
        float phase = hash1(seedF + float(i) * 17.0) * 6.283;
        float amp = 0.15 * hash1(seedF + float(i) * 31.0 + 100.0);
        coastNoise += amp * sin(angle * freq + phase);
    }
    // Higher frequency roughness
    coastNoise += 0.06 * noise(vec2(angle * 3.0 + seedF, dist * 10.0));
    coastNoise += 0.03 * noise(vec2(angle * 7.0 + seedF * 0.7, dist * 20.0));

    // Effective radius at this angle (irregular coastline)
    float localRadius = u_island_radius * (1.0 + coastNoise * u_bay_depth * 2.5);

    // Falloff from irregular boundary
    float falloff = smoothstep(localRadius, localRadius * 0.2, dist);

    // ── VOLCANIC PEAKS ────────────────────────────────────────
    // Peaks placed along a volcanic ridge (not randomly scattered)
    float ridgeAngle = hash1(seedF + 999.0) * 6.283; // ridge orientation
    vec2 ridgeDir = vec2(cos(ridgeAngle), sin(ridgeAngle));

    float peakContrib = 0.0;
    for (int i = 0; i < u_peak_count; i++) {
        // Place along ridge with some scatter
        float t = (float(i) / max(float(u_peak_count - 1), 1.0) - 0.5) * 0.5;
        vec2 peakPos = center + ridgeDir * t * u_island_radius;
        // Scatter perpendicular to ridge
        float scatter = (hash1(seedF + float(i) * 73.0) - 0.5) * 0.1;
        peakPos += vec2(-ridgeDir.y, ridgeDir.x) * scatter * u_island_radius;

        float d = length(uv - peakPos);
        // Each peak has different width and height
        float peakWidth = 0.03 + 0.04 * hash1(seedF + float(i) * 41.0);
        float peakScale = 0.5 + 0.5 * hash1(seedF + float(i) * 59.0);
        peakContrib += peakScale * exp(-d * d / (peakWidth * peakWidth));
    }
    peakContrib = min(peakContrib, 1.2);

    // ── RIDGE TERRAIN ─────────────────────────────────────────
    // Ridged noise gives volcanic mountain character
    float ridge = ridgedNoise(uv * 6.0 + seedF * 0.13, 5) * 0.4;

    // Warped fbm for natural-looking terrain detail
    float detail = warpedFbm(uv * 12.0 + seedF * 0.37, 5, 1.5) * 0.15;

    // ── COMBINE ELEVATION ─────────────────────────────────────
    float landHeight = peakContrib * u_peak_height + ridge * 300.0 + detail * 150.0 + 40.0;
    float elev = falloff * landHeight - 30.0;

    // ── RIVER VALLEYS ─────────────────────────────────────────
    // Carve valleys radiating from peaks (simple radial erosion)
    float valleyNoise = noise(vec2(angle * 8.0 + seedF * 1.7, 0.0));
    if (valleyNoise > 0.6 && elev > 0.0) {
        float valleyDepth = (valleyNoise - 0.6) * 2.5; // 0 to 1
        float valleyWidth = smoothstep(0.0, localRadius * 0.8, dist); // deeper near coast
        elev -= valleyDepth * valleyWidth * elev * 0.4;
    }

    // ── SEAMOUNT BATHYMETRY (Sipadan-style) ─────────────────
    // Narrow fringing reef, then VERTICAL WALL drop-off

    // Reef shelf: narrow band just offshore, following irregular coastline
    float shelfEdge = localRadius + u_reef_width * 0.5; // narrow shelf
    float wallBase = localRadius + u_reef_width;         // wall starts here

    if (elev < 0.0 && dist < shelfEdge && dist > localRadius * 0.85) {
        // Shallow reef flat: 2-10m depth with coral texture
        float shelfPos = smoothstep(shelfEdge, localRadius * 0.9, dist);
        float reefNoise = noise(uv * 40.0 + seedF * 2.1) * 4.0;
        float reefDepth = mix(-12.0, -2.0 - reefNoise, shelfPos);
        elev = max(elev, reefDepth);
    }

    // The Wall: extreme vertical drop from reef shelf to deep
    // Sipadan drops from -10m to -600m in ~50 horizontal meters
    if (dist > shelfEdge && dist < wallBase + 0.02) {
        float wallProgress = smoothstep(shelfEdge, shelfEdge + 0.008, dist); // very narrow transition
        float wallDepth = mix(-12.0, -800.0, wallProgress * wallProgress); // quadratic = steeper top
        // Add wall texture: overhangs, crevices
        float wallNoise = noise(vec2(angle * 20.0 + seedF, dist * 500.0)) * 50.0;
        wallDepth += wallNoise * wallProgress;
        elev = min(elev, wallDepth);
    }

    // Deep ocean floor: seamount base
    if (dist > wallBase) {
        float distFromWall = dist - wallBase;
        // Seamount pillar: stays deep close to island, gradually deeper further out
        float pillarDepth = -800.0 - distFromWall * 3000.0; // slopes away from seamount
        float floorNoise = fbm(uv * 5.0 + seedF * 0.7, 3) * 200.0;
        pillarDepth += floorNoise;
        pillarDepth = max(pillarDepth, -4000.0); // ocean floor cap
        elev = min(elev, pillarDepth);
    }

    // Ensure ocean beyond island (cleanup any land artifacts from noise)
    if (dist > localRadius * 1.05 && falloff < 0.05 && elev > -5.0) {
        elev = min(elev, -10.0);
    }

    // ── DERIVED CHANNELS ──────────────────────────────────────
    // Slope from central differences on the full elevation
    // We approximate by evaluating nearby — not perfect but avoids a second pass
    vec2 ddx = vec2(1.0 / float(u_grid_res), 0.0);
    vec2 ddy = vec2(0.0, 1.0 / float(u_grid_res));
    // Recompute elevation at neighbors (simplified — use same formula)
    float distL = length(uv - ddx - center);
    float distR = length(uv + ddx - center);
    float distD = length(uv - ddy - center);
    float distU = length(uv + ddy - center);
    float slopeEst = length(vec2(distR - distL, distU - distD)) * float(u_grid_res);
    // Scale by terrain roughness
    float slopeVal = slopeEst * abs(elev) * 0.001;
    slopeVal = clamp(slopeVal, 0.0, 5.0);

    // Coast distance: approximate from elevation gradient
    float coastDist = abs(elev) / max(slopeVal * DOMAIN_SIZE + 100.0, 100.0);
    coastDist = clamp(coastDist, 0.0, 1.0);

    // Soil type: volcanic at high elevation, alluvial at low, sandy at coast
    float soilType = clamp(elev / max(u_peak_height, 1.0) + detail + 0.2, 0.0, 1.0);

    imageStore(outTex, px, vec4(elev, soilType, slopeVal, coastDist));
}
)";
}

// ── Ocean surface shader ──────────────────────────────────────

std::string buildOceanSurfaceShaderBody() {
    return R"(
uniform sampler2D u_ocean_prev;   // previous ocean surface state
uniform sampler2D u_atmo_surface; // atmosphere surface (wind)
uniform float u_dt;               // physical timestep in seconds
uniform int u_tick;
uniform vec2 u_bg_current;
uniform float u_solar_intensity;
uniform float u_ocean_friction;

const float GRAVITY = 0.1;
const float CORIOLIS = 0.00005;
const float WIND_DRAG = 0.01;     // increased from 0.003 — wind changes should visibly affect currents
const float PI = 3.14159265;
const float TIDAL_PERIOD = 720.0;  // 12-hour tidal cycle in ticks (60s/tick)
const float TIDAL_AMP = 1.5;       // tidal amplitude in meters
const float WAVE_COUPLING = 0.15;  // neighbor coupling for wave propagation
const float WAVE_DAMP = 0.97;      // wave height damping per step (gentler than 0.95)

// Diurnal cycle: returns solar factor 0-1 (0=midnight, 1=noon)
float solarFactor(int tick) {
    float timeOfDay = mod(float(tick) * 60.0, 86400.0); // seconds in day, 60s per tick
    return max(0.0, sin(timeOfDay / 86400.0 * 2.0 * PI - PI * 0.5));
}

// Simple hash for wave noise generation
float oceanHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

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

    float depth = -elev;
    float dx = cellSize();
    float solar = solarFactor(u_tick);

    // Read previous state
    vec4 prev = texture(u_ocean_prev, uv);
    float u = prev.r;
    float v = prev.g;
    float h = prev.b;
    float sst = prev.a;

    // Initialize SST with thermocline structure
    if (u_tick == 0) {
        float initDepthCooling = 25.0 * (1.0 - exp(-depth * 0.003));
        sst = 29.0 - initDepthCooling - abs(uv.y - 0.5) * 6.0;
    }

    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Neighbor heights for pressure gradient
    float hL = texture(u_ocean_prev, uv - vec2(texel.x, 0)).b;
    float hR = texture(u_ocean_prev, uv + vec2(texel.x, 0)).b;
    float hD = texture(u_ocean_prev, uv - vec2(0, texel.y)).b;
    float hU = texture(u_ocean_prev, uv + vec2(0, texel.y)).b;

    float eL = elevation(px + ivec2(-1, 0));
    float eR = elevation(px + ivec2( 1, 0));
    float eD = elevation(px + ivec2( 0,-1));
    float eU = elevation(px + ivec2( 0, 1));
    if (eL >= 0.0) hL = h;
    if (eR >= 0.0) hR = h;
    if (eD >= 0.0) hD = h;
    if (eU >= 0.0) hU = h;

    float dhdx = (hR - hL) / (2.0 * dx);
    float dhdy = (hU - hD) / (2.0 * dx);

    // Wind stress from atmosphere
    vec4 atmo = texture(u_atmo_surface, uv);
    float windU = atmo.r;
    float windV = atmo.g;
    float windSpeed = length(vec2(windU, windV));
    float stressU = WIND_DRAG * windU * windSpeed / max(depth, 1.0);
    float stressV = WIND_DRAG * windV * windSpeed / max(depth, 1.0);

    // === TIDAL CYCLE ===
    // Semi-diurnal tidal oscillation: 12-hour period at 60s per tick = 720 ticks
    float tidalPhase = float(u_tick) * 2.0 * PI / TIDAL_PERIOD;
    float tidal = TIDAL_AMP * sin(tidalPhase);

    // Tidal current: oscillating velocity near the coast (depth < 30m)
    // Strongest in shallow water, zero in deep ocean
    float tidalShallowFactor = clamp(1.0 - depth / 30.0, 0.0, 1.0);
    float tidalCurrentMag = 0.3 * sin(tidalPhase) * tidalShallowFactor;
    // Neighbor depth for gradient
    float depthL = eL < 0.0 ? -eL : 0.0;
    float depthR = eR < 0.0 ? -eR : 0.0;
    float depthD = eD < 0.0 ? -eD : 0.0;
    float depthU = eU < 0.0 ? -eU : 0.0;
    // Tidal current flows along isobaths (perpendicular to depth gradient)
    vec2 depthGrad = vec2(depthR - depthL, depthU - depthD);
    float depthGradLen = length(depthGrad);
    vec2 tidalDir = depthGradLen > 0.01 ? vec2(-depthGrad.y, depthGrad.x) / depthGradLen : vec2(1.0, 0.0);
    float tidalAccelU = tidalCurrentMag * tidalDir.x * 0.01;
    float tidalAccelV = tidalCurrentMag * tidalDir.y * 0.01;

    // Thermal wind: SST gradient drives surface currents (warm water is lighter)
    float sstL = texture(u_ocean_prev, uv - vec2(texel.x, 0)).a;
    float sstR = texture(u_ocean_prev, uv + vec2(texel.x, 0)).a;
    float sstD = texture(u_ocean_prev, uv - vec2(0, texel.y)).a;
    float sstU = texture(u_ocean_prev, uv + vec2(0, texel.y)).a;
    float thermalU = -0.001 * (sstR - sstL) / (2.0 * dx);
    float thermalV = -0.001 * (sstU - sstD) / (2.0 * dx);

    // Momentum update (friction from uniform) + tidal forcing
    float du = (-GRAVITY * dhdx + stressU + thermalU + tidalAccelU - u_ocean_friction * u + CORIOLIS * v) * u_dt;
    float dv = (-GRAVITY * dhdy + stressV + thermalV + tidalAccelV - u_ocean_friction * v - CORIOLIS * u) * u_dt;

    float damping = 1.0 / (1.0 + u_ocean_friction * u_dt);
    u = (u + du) * damping;
    v = (v + dv) * damping;

    float maxVel = dx / u_dt;
    u = clamp(u, -maxVel, maxVel);
    v = clamp(v, -maxVel, maxVel);

    // === WAVE HEIGHT UPDATE WITH REFRACTION ===
    float uL = texture(u_ocean_prev, uv - vec2(texel.x, 0)).r;
    float uR = texture(u_ocean_prev, uv + vec2(texel.x, 0)).r;
    float vD = texture(u_ocean_prev, uv - vec2(0, texel.y)).g;
    float vU = texture(u_ocean_prev, uv + vec2(0, texel.y)).g;
    if (eL >= 0.0) uL = 0.0;
    if (eR >= 0.0) uR = 0.0;
    if (eD >= 0.0) vD = 0.0;
    if (eU >= 0.0) vU = 0.0;

    float divergence = ((uR - uL) + (vU - vD)) / (2.0 * dx);
    float laplacianH = (hL + hR + hD + hU - 4.0 * h) / (dx * dx);
    float cL2 = GRAVITY * min(depthL > 0.0 ? depthL : depth, 200.0);
    float cR2 = GRAVITY * min(depthR > 0.0 ? depthR : depth, 200.0);
    float cD2 = GRAVITY * min(depthD > 0.0 ? depthD : depth, 200.0);
    float cU2 = GRAVITY * min(depthU > 0.0 ? depthU : depth, 200.0);
    float cAvg = (cL2 + cR2 + cD2 + cU2) * 0.25;
    float propagation = WAVE_COUPLING * cAvg * laplacianH * u_dt * u_dt;
    float waveNoise = oceanHash(uv * 50.0 + vec2(float(u_tick) * 0.1, float(u_tick) * 0.07)) * 2.0 - 1.0;
    float windWaveForcing = windSpeed * waveNoise * 0.001 * u_dt;
    h -= depth * divergence * u_dt * 0.01;
    h += propagation;
    h += windWaveForcing;
    float tidalWaveContrib = tidal * tidalShallowFactor;
    h = mix(h, tidalWaveContrib, 0.02 * tidalShallowFactor);
    h *= WAVE_DAMP;
    h = clamp(h, -10.0, 10.0);

    // SST evolution with diurnal cycle
    // Deep water is COLD (thermocline), shallow water is WARM (solar heated)
    // Typical tropical ocean: 29C surface, 4C at 1000m
    float depthCooling = 25.0 * (1.0 - exp(-depth * 0.003)); // exponential thermocline
    float baseSST = 29.0 - depthCooling; // 29C at surface, ~4C at 1000m+
    // Latitude variation
    baseSST -= abs(uv.y - 0.5) * 6.0;

    // Diurnal perturbation — stronger in shallow water
    float depthFactor = 1.0 / (1.0 + depth * 0.01);
    float diurnalSwing = 2.5 * u_solar_intensity * depthFactor;
    float targetSST = baseSST + diurnalSwing * (solar - 0.5);
    // Wind cooling
    targetSST -= 0.3 * windSpeed * depthFactor;

    // === UPWELLING-DRIVEN SST COOLING ===
    // Detect seamount wall in the surface layer (steep bathymetry).
    // Where the wall exists, cold nutrient-rich water from below cools SST.
    float maxElevDiff = max(max(abs(elev - eL), abs(elev - eR)),
                            max(abs(elev - eD), abs(elev - eU)));
    float wallPresent = step(100.0, maxElevDiff);

    // Proximity to the wall: use distance to coast as proxy
    float coastD = distToCoast(px);
    float nearWallFade = smoothstep(0.08, 0.0, coastD);

    // Upwelling cooling: cold deep water (~12C mid-depth) mixes into surface
    float midDepthTemp = 12.0;
    float upwellCooling = wallPresent * max(sst - midDepthTemp, 0.0) * 0.02;
    upwellCooling += nearWallFade * max(sst - midDepthTemp, 0.0) * 0.005;
    targetSST -= upwellCooling;

    // Faster relaxation so temperature structure establishes quickly
    sst = mix(sst, targetSST, 0.05);

    // SST diffusion from neighbors (gentle)
    float sstAvg = (sstL + sstR + sstD + sstU) * 0.25;
    sst = mix(sst, sstAvg, 0.002);
    sst = clamp(sst, 2.0, 35.0);

    // === BACKGROUND CURRENT FORCING ===
    // Gentle body force — NOT a direct velocity relaxation.
    // This adds acceleration toward the background, but doesn't kill local dynamics.
    float bgAccel = 0.0005; // m/s^2 — takes ~1000s to accelerate 0.5 m/s from rest
    u += (u_bg_current.x - u) * bgAccel * u_dt;
    v += (u_bg_current.y - v) * bgAccel * u_dt;

    // Boundary inflow: strong only at the very outer ring
    float distFromCenter = length(uv - vec2(0.5));
    if (distFromCenter > 0.45) {
        float t = smoothstep(0.45, 0.5, distFromCenter);
        u = mix(u, u_bg_current.x, t * t * 0.5);
        v = mix(v, u_bg_current.y, t * t * 0.5);
        // Boundary SST respects thermocline — don't force uniform 27C
        float bndSST = 29.0 - 25.0 * (1.0 - exp(-depth * 0.003));
        sst = mix(sst, bndSST, t * 0.03);
    }

    imageStore(outTex, px, vec4(u, v, h, sst));
}
)";
}

// ── Atmosphere surface shader ─────────────────────────────────

std::string buildAtmoSurfaceShaderBody() {
    return R"(
uniform sampler2D u_atmo_prev;    // previous atmosphere state
uniform sampler2D u_ocean_surface; // ocean surface (for SST -> evaporation)
uniform float u_dt;
uniform int u_tick;

uniform float u_trade_wind_speed;
uniform float u_solar_intensity;
uniform float u_evap_rate;
uniform float u_atmo_friction;
uniform float u_precip_threshold;

const float PRESSURE_SPEED = 0.5;
const float CORIOLIS = 0.00005;
const float BASE_EVAP = 0.00002;
const float PI = 3.14159265;

// Diurnal cycle
float solarFactor(int tick) {
    float timeOfDay = mod(float(tick) * 60.0, 86400.0);
    return max(0.0, sin(timeOfDay / 86400.0 * 2.0 * PI - PI * 0.5));
}

// Hash for thunderstorm cell noise
float atmoSfcHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);
    float dx = cellSize();
    float solar = solarFactor(u_tick);

    vec4 prev = texture(u_atmo_prev, uv);
    float windU = prev.r;
    float windV = prev.g;
    float humidity = prev.b;
    float pressure = prev.a;

    // Trade wind from uniform (easterly + slight northward)
    vec2 TRADE_WIND = vec2(-u_trade_wind_speed, u_trade_wind_speed * 0.2);

    // Initialize on first tick
    if (u_tick == 0) {
        windU = TRADE_WIND.x;
        windV = TRADE_WIND.y;
        humidity = 0.6;
        pressure = 1013.0;
    }

    vec2 texel = vec2(1.0 / float(u_grid_res));

    // === THERMAL FORCING: Land-sea breeze from differential heating ===
    vec4 ocean = texture(u_ocean_surface, uv);
    float sst = ocean.a;

    // Land heats fast during day, cools fast at night. Scaled by solar_intensity.
    float landTemp = 25.0 + 15.0 * solar * u_solar_intensity;
    float oceanTemp = max(sst, 26.0);     // SST, at least 26C
    float localTemp = (elev >= 0.0) ? landTemp - elev * 0.006 : oceanTemp; // lapse rate on land

    // Thermal pressure: hot air rises -> low pressure
    // Stronger contrast so land-sea breeze is visible
    float thermalPressure = 1013.0 - (localTemp - 28.0) * 2.0;

    // Pressure gradient from neighbors
    float pL = texture(u_atmo_prev, uv - vec2(texel.x, 0)).a;
    float pR = texture(u_atmo_prev, uv + vec2(texel.x, 0)).a;
    float pD = texture(u_atmo_prev, uv - vec2(0, texel.y)).a;
    float pU = texture(u_atmo_prev, uv + vec2(0, texel.y)).a;

    float dpdx = (pR - pL) / (2.0 * dx);
    float dpdy = (pU - pD) / (2.0 * dx);

    // Wind forcing: pressure gradient + Coriolis + trade wind relaxation
    // Use implicit friction for stability: u_new = (u_old + forcing*dt) / (1 + friction*dt)
    float forcingU = -dpdx * PRESSURE_SPEED + CORIOLIS * windV;
    float forcingV = -dpdy * PRESSURE_SPEED - CORIOLIS * windU;
    float frictionDamp = 1.0 / (1.0 + u_atmo_friction * u_dt);
    windU = (windU + forcingU * u_dt + u_atmo_friction * TRADE_WIND.x * u_dt) * frictionDamp;
    windV = (windV + forcingV * u_dt + u_atmo_friction * TRADE_WIND.y * u_dt) * frictionDamp;

    // Orographic forcing — wind blocked by terrain, humidity wrung out
    if (elev > 0.0) {
        float terrainFactor = clamp(elev / 300.0, 0.0, 0.9); // stronger blocking
        windU *= (1.0 - terrainFactor);
        windV *= (1.0 - terrainFactor);

        // Orographic lift -> precipitation (much stronger)
        float windSpeed = length(vec2(windU, windV));
        float slopeVal = slope(px);
        float liftFactor = slopeVal * windSpeed * 0.1; // 5x stronger
        humidity -= liftFactor * u_dt;

        // Land evapotranspiration adds some moisture back
        humidity += 0.00001 * u_dt;
    }

    // Evaporation from ocean (scaled by evap_rate uniform)
    if (elev < 0.0) {
        float windSpeed = length(vec2(windU, windV));
        float evap = BASE_EVAP * u_evap_rate * max(sst - 20.0, 0.0) * (windSpeed + 1.0) * (0.5 + 0.5 * solar * u_solar_intensity);
        humidity += evap * u_dt;
    }

    // Convective rainfall: threshold from uniform
    if (humidity > u_precip_threshold) {
        float excess = humidity - u_precip_threshold;
        float convFactor = (elev > 0.0) ? (1.0 + 2.0 * solar * u_solar_intensity) : 1.0;
        humidity -= excess * 0.2 * convFactor * u_dt;
    }

    // ── THUNDERSTORM CELLS ───────────────────────────────────
    // Over hot land during the day (high solar, high humidity),
    // create localized convective bursts with intense rain and
    // strong downdraft winds.
    if (elev > 0.0 && solar > 0.5 && humidity > 0.45) {
        // Cell noise: discrete thunderstorm cells that evolve over time
        float cellScale = 8.0; // ~2.5km cells in 20km domain
        vec2 cellCoord = floor(uv * cellScale);

        // Time-varying cell activation: cells pulse on/off over ~30 ticks
        float cellSeed = atmoSfcHash(cellCoord * 7.13 + vec2(0.31, 0.97));
        float cellPhase = cellSeed * 100.0 + float(u_tick) * 0.1;
        float cellActive = max(0.0, sin(cellPhase) - 0.6) / 0.4;

        // Conditions: strong daytime heating + humid air
        float heatStr = clamp((solar - 0.5) * 2.0, 0.0, 1.0);
        float moistStr = clamp((humidity - 0.45) / 0.35, 0.0, 1.0);
        float stormStr = cellActive * heatStr * moistStr;

        if (stormStr > 0.01) {
            // Intense localized rain: dump humidity rapidly
            float burstRain = stormStr * 0.5;
            humidity -= burstRain * u_dt;

            // Downdraft: strong outflow wind radiating from cell center
            vec2 cellCenter = (cellCoord + vec2(0.5)) / cellScale;
            vec2 offset = uv - cellCenter;
            float dist = length(offset);
            float outflowRadius = 0.5 / cellScale;

            if (dist < outflowRadius && dist > 0.001) {
                vec2 outflowDir = offset / dist;
                float outflowStr = stormStr * 4.0 * (1.0 - dist / outflowRadius);
                windU += outflowDir.x * outflowStr;
                windV += outflowDir.y * outflowStr;
            }

            // Pressure drop under the storm cell
            pressure -= stormStr * 2.0 * u_dt;
        }
    }

    humidity = clamp(humidity, 0.0, 1.0);

    // Pressure: relax toward thermal equilibrium (no explicit wave equation — too unstable)
    // Thermal pressure drives the dynamics; divergence provides small correction
    float uL = texture(u_atmo_prev, uv - vec2(texel.x, 0)).r;
    float uR = texture(u_atmo_prev, uv + vec2(texel.x, 0)).r;
    float vD = texture(u_atmo_prev, uv - vec2(0, texel.y)).g;
    float vU = texture(u_atmo_prev, uv + vec2(0, texel.y)).g;
    float divergence = ((uR - uL) + (vU - vD)) / (2.0 * dx);
    // Pressure from divergence + thermal relaxation
    pressure -= 0.05 * divergence * u_dt;
    // Moderate relaxation toward thermal equilibrium — slow enough for patterns to develop
    pressure = mix(pressure, thermalPressure, 0.02);
    // Clamp for safety
    pressure = clamp(pressure, 990.0, 1030.0);

    // === CIRCULAR BOUNDARY FORCING: Sustained trade wind ===
    float distFromCenter = length(uv - vec2(0.5));
    float bndStart = 0.38;
    if (distFromCenter > bndStart) {
        float t = smoothstep(bndStart, 0.5, distFromCenter);
        windU = mix(windU, TRADE_WIND.x, t * 0.4);
        windV = mix(windV, TRADE_WIND.y, t * 0.4);
        humidity = mix(humidity, 0.6, t * 0.3);
        pressure = mix(pressure, 1013.0, t * 0.3);
    }

    imageStore(outTex, px, vec4(windU, windV, humidity, pressure));
}
)";
}

// ── Ocean mid-depth shader ───────────────────────────────────

std::string buildOceanMidShaderBody() {
    return R"(
uniform sampler2D u_ocean_mid_prev;  // previous ocean mid state
uniform sampler2D u_ocean_surface;   // surface layer (SST)
uniform sampler2D u_ocean_deep;      // deep layer (bottom temp)
uniform float u_dt;
uniform int u_tick;

const float CORIOLIS = 0.00005;
const float FRICTION = 0.002;
const float DIFFUSION_T = 0.001;  // thermal diffusion coefficient
const float DIFFUSION_S = 0.0005; // salinity diffusion coefficient
const float VERT_MIX = 0.0002;   // vertical mixing rate
const float DENSITY_COEFF = 0.01; // geostrophic flow from density gradient
const float UPWELLING_MIX_MULT = 10.0; // vertical mixing boost at seamount wall

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);

    // Only active in ocean cells with depth > 50m
    if (elev >= 0.0 || (-elev) <= 50.0) {
        imageStore(outTex, px, vec4(0.0));
        return;
    }

    float depth = -elev;
    float dx = cellSize();
    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Read previous state: velocity.xy, temperature, salinity
    vec4 prev = texture(u_ocean_mid_prev, uv);
    float u = prev.r;
    float v = prev.g;
    float temp = prev.b;
    float sal = prev.a;

    // Initialize on first tick
    if (u_tick == 0) {
        temp = 12.0; // mid-depth baseline temperature
        sal = 35.0;  // typical ocean salinity (PSU)
        u = 0.0;
        v = 0.0;
    }

    // Read surface SST for vertical mixing
    vec4 surfData = texture(u_ocean_surface, uv);
    float sst = surfData.a;
    float surfU = surfData.r;
    float surfV = surfData.g;

    // Read deep layer temperature for vertical mixing
    vec4 deepData = texture(u_ocean_deep, uv);
    float deepTemp = deepData.a;

    // Neighbor temperature and salinity for horizontal density gradients
    float tL = texture(u_ocean_mid_prev, uv - vec2(texel.x, 0)).b;
    float tR = texture(u_ocean_mid_prev, uv + vec2(texel.x, 0)).b;
    float tD = texture(u_ocean_mid_prev, uv - vec2(0, texel.y)).b;
    float tU = texture(u_ocean_mid_prev, uv + vec2(0, texel.y)).b;

    float sL = texture(u_ocean_mid_prev, uv - vec2(texel.x, 0)).a;
    float sR = texture(u_ocean_mid_prev, uv + vec2(texel.x, 0)).a;
    float sD = texture(u_ocean_mid_prev, uv - vec2(0, texel.y)).a;
    float sU = texture(u_ocean_mid_prev, uv + vec2(0, texel.y)).a;

    // Mask land neighbors
    float eL = elevation(px + ivec2(-1, 0));
    float eR = elevation(px + ivec2( 1, 0));
    float eD = elevation(px + ivec2( 0,-1));
    float eU = elevation(px + ivec2( 0, 1));
    if (eL >= 0.0 || (-eL) <= 50.0) { tL = temp; sL = sal; }
    if (eR >= 0.0 || (-eR) <= 50.0) { tR = temp; sR = sal; }
    if (eD >= 0.0 || (-eD) <= 50.0) { tD = temp; sD = sal; }
    if (eU >= 0.0 || (-eU) <= 50.0) { tU = temp; sU = sal; }

    // === SEAMOUNT WALL UPWELLING DETECTION ===
    // Detect steep bathymetry: elevation difference > 100m with any neighbor
    // means we are at or near the vertical wall.  When current hits the wall
    // the horizontal flow is deflected upward, dramatically increasing
    // vertical mixing (cold nutrient-rich deep water pushed to surface).
    float depthL = eL < 0.0 ? -eL : 0.0;
    float depthR = eR < 0.0 ? -eR : 0.0;
    float depthD = eD < 0.0 ? -eD : 0.0;
    float depthU = eU < 0.0 ? -eU : 0.0;

    float maxElevDiff = max(max(abs(elev - eL), abs(elev - eR)),
                            max(abs(elev - eD), abs(elev - eU)));
    float isWall = step(100.0, maxElevDiff); // 1.0 if any neighbor differs by >100m

    // Bathymetry gradient: points from shallow toward deep
    vec2 bathGrad = vec2(depthR - depthL, depthU - depthD);
    float bathGradLen = length(bathGrad);
    vec2 wallNormal = bathGradLen > 0.001 ? bathGrad / bathGradLen : vec2(0.0);

    // Current impinging on wall: dot(current, -wallNormal) > 0 means flow toward wall
    vec2 currentVec = vec2(surfU, surfV);
    float impingement = max(dot(currentVec, -wallNormal), 0.0);
    float impingeFactor = clamp(impingement * 5.0, 0.0, 1.0);

    // Upwelling strength: wall present AND current hitting it
    float upwellStr = isWall * impingeFactor;

    // Effective vertical mixing rate: boosted 10x at wall upwelling sites
    float vertMixRate = VERT_MIX * (1.0 + (UPWELLING_MIX_MULT - 1.0) * upwellStr);

    // Density proxy: rho ~ -alpha*T + beta*S (simplified linear equation of state)
    float alpha = 0.0002; // thermal expansion
    float beta  = 0.0008; // haline contraction
    float rhoL = -alpha * tL + beta * sL;
    float rhoR = -alpha * tR + beta * sR;
    float rhoD = -alpha * tD + beta * sD;
    float rhoU = -alpha * tU + beta * sU;

    // Geostrophic velocity from density gradient (thermal wind relation, simplified)
    float drhodx = (rhoR - rhoL) / (2.0 * dx);
    float drhody = (rhoU - rhoD) / (2.0 * dx);

    // Geostrophic balance: f*v = g/rho0 * dp/dx  =>  flow perpendicular to density gradient
    float geoU = -DENSITY_COEFF * drhody / max(CORIOLIS, 1.0e-6);
    float geoV =  DENSITY_COEFF * drhodx / max(CORIOLIS, 1.0e-6);

    // Clamp geostrophic velocities to reasonable range
    geoU = clamp(geoU, -0.5, 0.5);
    geoV = clamp(geoV, -0.5, 0.5);

    // Momentum update: relax toward geostrophic flow
    float du = (-FRICTION * (u - geoU) + CORIOLIS * v) * u_dt;
    float dv = (-FRICTION * (v - geoV) - CORIOLIS * u) * u_dt;
    float damping = 1.0 / (1.0 + FRICTION * u_dt);
    u = (u + du) * damping;
    v = (v + dv) * damping;

    // CFL clamp
    float maxVel = dx / u_dt;
    u = clamp(u, -maxVel, maxVel);
    v = clamp(v, -maxVel, maxVel);

    // Temperature: horizontal diffusion
    float lapT = (tL + tR + tD + tU - 4.0 * temp) / (dx * dx);
    temp += DIFFUSION_T * lapT * u_dt;

    // Temperature: vertical mixing with surface and deep
    // At upwelling sites the boosted vertMixRate pushes cold mid-depth
    // water toward the surface (and pulls surface warmth down).
    temp += vertMixRate * (sst - temp) * u_dt;
    if (depth > 200.0) {
        temp += vertMixRate * 0.5 * (deepTemp - temp) * u_dt;
    }
    temp = clamp(temp, 2.0, 30.0);

    // Salinity: horizontal diffusion
    float lapS = (sL + sR + sD + sU - 4.0 * sal) / (dx * dx);
    sal += DIFFUSION_S * lapS * u_dt;

    // Salinity: surface evaporation increases salinity, coastal freshwater decreases it
    float windSpeed = length(surfData.rg);
    float evapEffect = 0.00001 * windSpeed * sst;
    sal += evapEffect * u_dt;

    float coastD = distToCoast(px);
    if (coastD < 0.05) {
        float freshwaterInflux = 0.001 * (0.05 - coastD) / 0.05;
        sal -= freshwaterInflux * u_dt;
    }
    sal = clamp(sal, 30.0, 40.0);

    imageStore(outTex, px, vec4(u, v, temp, sal));
}
)";
}

// ── Ocean deep shader ────────────────────────────────────────

std::string buildOceanDeepShaderBody() {
    return R"(
uniform sampler2D u_ocean_deep_prev; // previous ocean deep state
uniform sampler2D u_ocean_mid;       // mid-depth layer
uniform float u_dt;
uniform int u_tick;

const float FRICTION = 0.01;      // heavy damping for deep currents
const float DIFFUSION_T = 0.0002; // very slow thermal diffusion
const float SEDIMENT_PICKUP = 0.0001;
const float SEDIMENT_DEPOSIT = 0.005;
const float DENSITY_COEFF = 0.005;
const float CORIOLIS = 0.00005;

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);

    // Only active in deep ocean cells (depth > 200m)
    if (elev >= 0.0 || (-elev) <= 200.0) {
        imageStore(outTex, px, vec4(0.0));
        return;
    }

    float depth = -elev;
    float dx = cellSize();
    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Read previous state: velocity.xy, sediment_load, temperature
    vec4 prev = texture(u_ocean_deep_prev, uv);
    float u = prev.r;
    float v = prev.g;
    float sediment = prev.b;
    float temp = prev.a;

    // Initialize on first tick
    if (u_tick == 0) {
        u = 0.0;
        v = 0.0;
        sediment = 0.0;
        temp = 3.0; // near-freezing deep ocean baseline
    }

    // Read mid layer for temperature coupling
    vec4 midData = texture(u_ocean_mid, uv);
    float midTemp = midData.b;

    // Neighbor temperature for density-driven flow
    float tL = texture(u_ocean_deep_prev, uv - vec2(texel.x, 0)).a;
    float tR = texture(u_ocean_deep_prev, uv + vec2(texel.x, 0)).a;
    float tD = texture(u_ocean_deep_prev, uv - vec2(0, texel.y)).a;
    float tU = texture(u_ocean_deep_prev, uv + vec2(0, texel.y)).a;

    // Mask out non-deep neighbors
    float eL = elevation(px + ivec2(-1, 0));
    float eR = elevation(px + ivec2( 1, 0));
    float eD = elevation(px + ivec2( 0,-1));
    float eU = elevation(px + ivec2( 0, 1));
    if (eL >= 0.0 || (-eL) <= 200.0) { tL = temp; }
    if (eR >= 0.0 || (-eR) <= 200.0) { tR = temp; }
    if (eD >= 0.0 || (-eD) <= 200.0) { tD = temp; }
    if (eU >= 0.0 || (-eU) <= 200.0) { tU = temp; }

    // Bathymetry-following: density gradient drives flow along bottom
    float dtdx = (tR - tL) / (2.0 * dx);
    float dtdy = (tU - tD) / (2.0 * dx);

    // Cold water sinks -> density increases -> drives flow toward warmer regions
    float geoU =  DENSITY_COEFF * dtdy / max(CORIOLIS, 1.0e-6);
    float geoV = -DENSITY_COEFF * dtdx / max(CORIOLIS, 1.0e-6);
    geoU = clamp(geoU, -0.1, 0.1);
    geoV = clamp(geoV, -0.1, 0.1);

    // Bathymetry slope pushes flow downhill
    float slopeVal = slope(px);
    float depthL = eL < 0.0 ? -eL : 0.0;
    float depthR = eR < 0.0 ? -eR : 0.0;
    float depthD = eD < 0.0 ? -eD : 0.0;
    float depthU = eU < 0.0 ? -eU : 0.0;
    float bathGradX = (depthR - depthL) / (2.0 * dx);
    float bathGradY = (depthU - depthD) / (2.0 * dx);
    geoU += 0.001 * bathGradX;
    geoV += 0.001 * bathGradY;

    // Momentum: relax toward bathymetry-driven flow with heavy damping
    float du = (-FRICTION * (u - geoU) + CORIOLIS * v) * u_dt;
    float dv = (-FRICTION * (v - geoV) - CORIOLIS * u) * u_dt;
    float damping = 1.0 / (1.0 + FRICTION * u_dt);
    u = (u + du) * damping;
    v = (v + dv) * damping;

    // CFL clamp (very conservative for deep layer)
    float maxVel = 0.5 * dx / u_dt;
    u = clamp(u, -maxVel, maxVel);
    v = clamp(v, -maxVel, maxVel);

    // Sediment dynamics
    float currentSpeed = length(vec2(u, v));
    // Pickup: proportional to speed * slope
    float pickup = SEDIMENT_PICKUP * currentSpeed * slopeVal;
    // Deposition: when speed drops, sediment settles
    float deposition = SEDIMENT_DEPOSIT * sediment * (1.0 - clamp(currentSpeed * 10.0, 0.0, 1.0));
    sediment += (pickup - deposition) * u_dt;
    sediment = clamp(sediment, 0.0, 1.0);

    // Temperature: nearly constant, slow diffusion from mid
    float lapT = (tL + tR + tD + tU - 4.0 * temp) / (dx * dx);
    temp += DIFFUSION_T * lapT * u_dt;
    temp += 0.00005 * (midTemp - temp) * u_dt; // very slow mixing from mid
    temp = clamp(temp, 1.0, 10.0);

    imageStore(outTex, px, vec4(u, v, sediment, temp));
}
)";
}

// ── Atmosphere mid-level shader ──────────────────────────────

std::string buildAtmoMidShaderBody() {
    return R"(
uniform sampler2D u_atmo_mid_prev;   // previous atmo mid state
uniform sampler2D u_atmo_surface;    // surface layer (wind, humidity)
uniform sampler2D u_atmo_upper;      // upper layer (pressure systems)
uniform sampler2D u_ocean_surface;   // ocean surface (SST for moisture)
uniform float u_dt;
uniform int u_tick;

const float FRICTION = 0.003;
const float CORIOLIS = 0.00005;
const float CONDENSATION_THRESHOLD = 0.75; // moisture level for cloud formation
const float CLOUD_DECAY = 0.002;           // cloud evaporation rate
const float MOISTURE_ADVECT = 0.0005;      // moisture pickup from surface layer

// Stronger easterly trade wind at altitude
const vec2 TRADE_WIND = vec2(-5.0, 0.8);

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);
    float dx = cellSize();
    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Read previous state: wind.xy, moisture, cloud_density
    vec4 prev = texture(u_atmo_mid_prev, uv);
    float windU = prev.r;
    float windV = prev.g;
    float moisture = prev.b;
    float clouds = prev.a;

    // Initialize on first tick
    if (u_tick == 0) {
        windU = TRADE_WIND.x;
        windV = TRADE_WIND.y;
        moisture = 0.4;
        clouds = 0.0;
    }

    // Read surface atmosphere for moisture source
    vec4 surfAtmo = texture(u_atmo_surface, uv);
    float surfHumidity = surfAtmo.b;

    // Read upper atmosphere for pressure-driven steering
    vec4 upperAtmo = texture(u_atmo_upper, uv);
    float upperWindU = upperAtmo.r;
    float upperWindV = upperAtmo.g;

    // Pressure gradient from upper-level pressure for steering
    float pL = texture(u_atmo_upper, uv - vec2(texel.x, 0)).b;
    float pR = texture(u_atmo_upper, uv + vec2(texel.x, 0)).b;
    float pD = texture(u_atmo_upper, uv - vec2(0, texel.y)).b;
    float pU = texture(u_atmo_upper, uv + vec2(0, texel.y)).b;

    float dpdx = (pR - pL) / (2.0 * dx);
    float dpdy = (pU - pD) / (2.0 * dx);

    // Wind update: trade wind relaxation + upper-level steering + pressure gradient
    float pressureForce = 30.0;
    float du = (-dpdx * pressureForce + CORIOLIS * windV
                - FRICTION * (windU - TRADE_WIND.x)
                + 0.0005 * (upperWindU - windU)) * u_dt;
    float dv = (-dpdy * pressureForce - CORIOLIS * windU
                - FRICTION * (windV - TRADE_WIND.y)
                + 0.0005 * (upperWindV - windV)) * u_dt;

    windU += du;
    windV += dv;

    // Orographic effects: terrain forces air upward
    if (elev > 0.0) {
        float terrainFactor = clamp(elev / 500.0, 0.0, 1.0);

        // Wind deflection over terrain
        windU *= (1.0 - 0.2 * terrainFactor);
        windV *= (1.0 - 0.2 * terrainFactor);

        // Orographic lift: windward side gets moisture pushed up -> condensation
        float slopeVal = slope(px);
        float windSpeed = length(vec2(windU, windV));
        float liftForce = slopeVal * windSpeed * terrainFactor;

        // Windward: moisture condenses -> rain + clouds
        float orographicRain = liftForce * 0.02 * u_dt;
        moisture -= orographicRain;
        clouds += orographicRain * 0.5;

        // Leeward (rain shadow): reduced moisture persists
        // This emerges naturally as wind carries depleted moisture past the peak
    }

    // Moisture advection from surface layer
    moisture += MOISTURE_ADVECT * (surfHumidity - moisture) * u_dt;

    // Condensation: moisture above threshold produces clouds
    if (moisture > CONDENSATION_THRESHOLD) {
        float excess = moisture - CONDENSATION_THRESHOLD;
        float condensation = excess * 0.05 * u_dt;
        moisture -= condensation;
        clouds += condensation;
    }

    // Cloud decay (evaporation of cloud droplets)
    clouds -= CLOUD_DECAY * clouds * u_dt;

    // ── SQUALL LINES ─────────────────────────────────────────
    // When moisture is high and wind convergence is strong,
    // create organized bands of intense cloud that propagate
    // along the wind direction.

    // Compute wind convergence (negative divergence) from surface layer
    float surfUL = texture(u_atmo_surface, uv - vec2(texel.x, 0)).r;
    float surfUR = texture(u_atmo_surface, uv + vec2(texel.x, 0)).r;
    float surfVD = texture(u_atmo_surface, uv - vec2(0, texel.y)).g;
    float surfVU = texture(u_atmo_surface, uv + vec2(0, texel.y)).g;
    float convergence = -((surfUR - surfUL) + (surfVU - surfVD)) / (2.0 * dx);

    // Squall trigger: strong convergence + high mid-level moisture
    if (convergence > 0.0001 && moisture > 0.55) {
        // Intensity scales with both moisture and convergence
        float squallStr = clamp(convergence * 5000.0, 0.0, 1.0)
                        * clamp((moisture - 0.55) / 0.3, 0.0, 1.0);

        // Organized band pattern: wave along the perpendicular to wind
        float windSpeed = length(vec2(windU, windV));
        vec2 windDir = (windSpeed > 0.01) ? vec2(windU, windV) / windSpeed : vec2(1.0, 0.0);
        vec2 perpDir = vec2(-windDir.y, windDir.x);

        // Propagating wave bands perpendicular to wind
        float bandPhase = dot(uv, perpDir) * 30.0 + float(u_tick) * 0.02;
        float bandPattern = max(0.0, sin(bandPhase));
        bandPattern *= bandPattern; // sharpen the bands

        // Add squall cloud bands
        float squallCloud = squallStr * bandPattern * 0.4;
        clouds += squallCloud * u_dt;

        // Squall lines consume moisture as they produce intense cloud
        moisture -= squallCloud * 0.3 * u_dt;
    }

    moisture = clamp(moisture, 0.0, 1.0);
    clouds = clamp(clouds, 0.0, 1.0);

    imageStore(outTex, px, vec4(windU, windV, moisture, clouds));
}
)";
}

// ── Atmosphere upper-level shader ────────────────────────────

std::string buildAtmoUpperShaderBody() {
    return R"(
uniform sampler2D u_atmo_upper_prev; // previous upper atmosphere state
uniform sampler2D u_atmo_mid;        // mid-level atmosphere
// NOTE: mid-level moisture used as proxy for warm SST (cyclone trigger)
uniform float u_dt;
uniform int u_tick;

const float FRICTION = 0.01;        // heavy damping — slow evolution
const float CORIOLIS = 0.00005;
const float PRESSURE_RELAX = 0.0005; // rate of relaxation toward pattern
const float TEMP_RELAX = 0.0002;
const float CYCLONE_MOISTURE_THRESH = 0.6; // mid-level moisture for cyclogenesis

// Simple hash for noise pattern (matches terrain shader)
float upperHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float upperNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = upperHash(i);
    float b = upperHash(i + vec2(1.0, 0.0));
    float c = upperHash(i + vec2(0.0, 1.0));
    float d = upperHash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float dx = cellSize();
    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Read previous state: wind.xy, pressure, temperature
    vec4 prev = texture(u_atmo_upper_prev, uv);
    float windU = prev.r;
    float windV = prev.g;
    float pressure = prev.b;
    float temp = prev.a;

    // Initialize on first tick
    if (u_tick == 0) {
        windU = -8.0; // strong upper-level easterly / jet
        windV = 0.0;
        pressure = 500.0; // hPa at ~5500m altitude
        temp = -20.0;     // upper atmosphere temperature (Celsius)
    }

    // Seasonal variation: sinusoidal modulation (one cycle per ~500 ticks)
    float season = sin(float(u_tick) * 6.2831853 / 500.0);

    // Slowly evolving pressure pattern: sinusoidal cells + noise
    // Creates high/low pressure systems that drift
    float driftPhase = float(u_tick) * 0.002;
    float patternPressure = 500.0
        + 5.0 * sin(uv.x * 6.2831853 * 2.0 + driftPhase)
              * cos(uv.y * 6.2831853 * 1.5 + driftPhase * 0.7)
        + 3.0 * season * sin(uv.y * 6.2831853 + driftPhase * 0.3)
        + 2.0 * (upperNoise(uv * 4.0 + vec2(driftPhase * 0.1, 0.0)) - 0.5);

    // Temperature pattern: cooler at edges, seasonal variation
    float patternTemp = -20.0
        + 5.0 * season
        + 3.0 * (0.5 - length(uv - vec2(0.5))) // slightly warmer center
        + 1.0 * (upperNoise(uv * 3.0 + vec2(0.0, driftPhase * 0.05)) - 0.5);

    // Relax pressure and temperature toward evolving pattern
    pressure += PRESSURE_RELAX * (patternPressure - pressure) * u_dt;
    temp += TEMP_RELAX * (patternTemp - temp) * u_dt;

    // Pressure gradient drives wind
    float pL = texture(u_atmo_upper_prev, uv - vec2(texel.x, 0)).b;
    float pR = texture(u_atmo_upper_prev, uv + vec2(texel.x, 0)).b;
    float pD = texture(u_atmo_upper_prev, uv - vec2(0, texel.y)).b;
    float pU = texture(u_atmo_upper_prev, uv + vec2(0, texel.y)).b;

    float dpdx = (pR - pL) / (2.0 * dx);
    float dpdy = (pU - pD) / (2.0 * dx);

    // Geostrophic wind at upper level (larger scale, slower response)
    float pressureForce = 20.0;
    float backgroundU = -8.0 + 2.0 * season; // seasonal jet variation
    float backgroundV = 0.5 * season;

    float du = (-dpdx * pressureForce + CORIOLIS * windV
                - FRICTION * (windU - backgroundU)) * u_dt;
    float dv = (-dpdy * pressureForce - CORIOLIS * windU
                - FRICTION * (windV - backgroundV)) * u_dt;

    // Heavy damping for stability
    float damping = 1.0 / (1.0 + FRICTION * u_dt);
    windU = (windU + du) * damping;
    windV = (windV + dv) * damping;

    // Read mid-level for weak coupling (upper drives mid, not the reverse,
    // but slight feedback keeps layers coherent)
    vec4 midData = texture(u_atmo_mid, uv);
    windU += 0.0001 * (midData.r - windU) * u_dt;
    windV += 0.0001 * (midData.g - windV) * u_dt;

    // ── TROPICAL CYCLONE FORMATION ───────────────────────────
    // When mid-level moisture is high (proxy for warm SST / deep convection)
    // and a low-pressure cell exists, amplify cyclonic rotation.
    // midData already read above: .b = moisture, .a = clouds
    float midMoisture = midData.b;
    float elev = elevation(px);

    if (elev < 0.0 && midMoisture > CYCLONE_MOISTURE_THRESH) {
        float pressureDeficit = max(0.0, 500.0 - pressure);

        // Moisture warmth factor: stronger as moisture exceeds threshold
        float warmth = clamp((midMoisture - CYCLONE_MOISTURE_THRESH) / 0.3, 0.0, 1.0);

        // Cyclone intensity: proportional to moisture * existing low pressure
        float cycloneStr = warmth * clamp(pressureDeficit / 10.0, 0.0, 1.0);

        // Use pressure gradient as proxy for radial direction from low center
        vec2 radial = normalize(vec2(dpdx, dpdy) + vec2(0.0001));
        float radialDist = length(vec2(dpdx, dpdy)) * dx * 50.0;
        radialDist = clamp(radialDist, 0.0, 1.0);

        // Tangential (cyclonic) direction: rotate radial 90 deg CCW
        vec2 tangential = vec2(-radial.y, radial.x);

        // Spiral inflow: mostly tangential with some inward component
        vec2 spiralWind = tangential * 8.0 - radial * 2.0;

        // Eyewall profile: strongest at moderate radius
        float eyewallProfile = radialDist * exp(1.0 - radialDist);
        float cycloneForce = cycloneStr * eyewallProfile * 0.15;

        windU += spiralWind.x * cycloneForce * u_dt;
        windV += spiralWind.y * cycloneForce * u_dt;

        // Deepen pressure in the core
        pressure -= 0.5 * cycloneStr * (1.0 - radialDist) * u_dt;
    }

    // Clamp wind
    windU = clamp(windU, -30.0, 30.0);
    windV = clamp(windV, -15.0, 15.0);

    // Clamp pressure and temperature
    pressure = clamp(pressure, 470.0, 530.0);
    temp = clamp(temp, -40.0, 0.0);

    imageStore(outTex, px, vec4(windU, windV, pressure, temp));
}
)";
}

// ── Min/Max reduction shader ─────────────────────────────────
// Scans the layer texture to find actual min/max of the displayed channel.
// Writes result to an SSBO so the composite shader can auto-normalize.

std::string buildMinMaxShaderBody() {
    return R"(
uniform sampler2D u_layer;
uniform int u_channel;        // 0=composite(use speed), 1=R, 2=G, 3=B, 4=A
uniform int u_display_mode;

layout(std430, binding = 0) buffer MinMaxBuf {
    uint minBits;
    uint maxBits;
};

// Atomic float min/max via integer atomics
// Encode float as uint preserving order for positive floats
uint floatToOrderedUint(float v) {
    uint u = floatBitsToUint(v);
    // If sign bit is set, flip all bits; otherwise flip sign bit only
    uint mask = uint(-int(u >> 31)) | 0x80000000u;
    return u ^ mask;
}

float orderedUintToFloat(uint u) {
    uint mask = ((u >> 31) - 1u) | 0x80000000u;
    return uintBitsToFloat(u ^ mask);
}

float getChannelValue(vec4 data) {
    if (u_channel == 1) return data.r;
    if (u_channel == 2) return data.g;
    if (u_channel == 3) return data.b;
    if (u_channel == 4) return data.a;
    // Channel 0 (composite): use speed for velocity layers, channel R otherwise
    if (u_display_mode >= 1 && u_display_mode <= 6) return length(data.rg);
    return data.r;
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    vec4 data = texture(u_layer, uv);
    float val = getChannelValue(data);

    // Skip zero values (masked cells like land in ocean layers)
    if (val == 0.0 && u_display_mode >= 1 && u_display_mode <= 3) return;
    if (val == 0.0 && u_display_mode >= 10) return;

    uint ordered = floatToOrderedUint(val);
    atomicMin(minBits, ordered);
    atomicMax(maxBits, ordered);
}
)";
}

// ── Composite display shader ──────────────────────────────────
// Reads one layer texture + terrain + colormap, writes display texture

std::string buildCompositeShaderBody() {
    return R"(
uniform sampler2D u_layer;
uniform int u_display_mode;     // 0=terrain, 1+=layers
uniform sampler1D u_colormap;
uniform int u_show_coastline;
uniform ivec2 u_resolution;
uniform vec2 u_center;
uniform float u_zoom;
uniform int u_tick;
uniform int u_channel;       // 0=composite, 1=R, 2=G, 3=B, 4=A
uniform vec2 u_norm_range;   // min/max from reduction pass (auto-normalized)

// All-layers samplers for terrain composite view
uniform sampler2D u_ocean_sfc;   // ocean surface: vel.xy, wave_h, SST
uniform sampler2D u_atmo_sfc;    // atmo surface: wind.xy, humidity, pressure
uniform sampler2D u_atmo_mid_layer; // atmo mid: wind.xy, moisture, cloud_density
uniform sampler2D u_soil_layer;  // soil: moisture, nutrients, erosion, sediment
uniform sampler2D u_flora_layer; // flora: density, type, canopy, health
uniform sampler2D u_fauna_layer; // fauna: population, species, migration, stress
uniform sampler2D u_reef_layer;  // reef: coral, algae, inverts, health
uniform sampler2D u_pelagic_layer; // pelagic: density, species, migration, feeding

// 3D camera
uniform int u_view3d;
uniform float u_cam_orbit;
uniform float u_cam_tilt;
uniform float u_cam_dist;
uniform float u_cam_height;   // vertical exaggeration

// ── Hash noise for LIC ────────────────────────────────────────
float licHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(443.897, 441.423, 437.195));
    p3 += dot(p3, p3.yzx + 19.19);
    return fract((p3.x + p3.y) * p3.z);
}

// ── Diurnal solar factor (matches atmo surface shader) ────────
const float PI = 3.14159265;
float solarFactor(int tick) {
    float timeOfDay = mod(float(tick) * 60.0, 86400.0);
    return max(0.0, sin(timeOfDay / 86400.0 * 2.0 * PI - PI * 0.5));
}

// ── Line Integral Convolution ─────────────────────────────────
// Traces streamlines through the velocity field and averages noise
// along the path to create directional streaks.
float computeLIC(vec2 uv, vec2 vel, float pixelSize) {
    float speed = length(vel);
    if (speed < 0.0001) return licHash(uv * 200.0); // no flow: just noise

    vec2 dir = vel / speed;
    float sum = 0.0;
    float weight = 0.0;

    // Trace forward and backward along streamline
    const int LIC_STEPS = 20;
    float stepSize = pixelSize * 1.5; // step in UV space

    vec2 pos = uv;
    for (int i = 0; i < LIC_STEPS; i++) {
        float w = 1.0 - float(i) / float(LIC_STEPS); // taper weight
        sum += licHash(pos * 200.0) * w;
        weight += w;
        // Advect forward: read velocity at current position
        vec2 localVel = texture(u_layer, pos).rg;
        float localSpeed = length(localVel);
        if (localSpeed > 0.0001) {
            pos += normalize(localVel) * stepSize;
        } else {
            pos += dir * stepSize;
        }
        pos = clamp(pos, vec2(0.001), vec2(0.999));
    }

    // Backward trace
    pos = uv;
    for (int i = 0; i < LIC_STEPS; i++) {
        float w = 1.0 - float(i) / float(LIC_STEPS);
        sum += licHash(pos * 200.0) * w;
        weight += w;
        vec2 localVel = texture(u_layer, pos).rg;
        float localSpeed = length(localVel);
        if (localSpeed > 0.0001) {
            pos -= normalize(localVel) * stepSize;
        } else {
            pos -= dir * stepSize;
        }
        pos = clamp(pos, vec2(0.001), vec2(0.999));
    }

    return sum / max(weight, 0.001);
}

// ── Check if this display mode has velocity in channels RG ────
bool isVelocityLayer(int mode) {
    return mode == 1 || mode == 2 || mode == 3 ||  // ocean layers
           mode == 4 || mode == 5 || mode == 6;     // atmo layers
}

// ── Get scalar value for colormap ─────────────────────────────
float getScalarValue(int mode, vec4 data) {
    if (mode == 1) return clamp((data.a - 20.0) / 12.0, 0.0, 1.0);          // Ocean surface: SST
    if (mode == 2) return clamp((data.b - 5.0) / 20.0, 0.0, 1.0);           // Ocean mid: temp
    if (mode == 3) return clamp(data.b * 5.0 + length(data.rg) * 2.0, 0.0, 1.0); // Ocean deep: sediment
    if (mode == 4) return clamp(data.b, 0.0, 1.0);                           // Atmo surface: humidity
    if (mode == 5) return clamp(data.a * 2.0, 0.0, 1.0);                     // Atmo mid: clouds
    if (mode == 6) return clamp((data.b - 1000.0) / 26.0, 0.0, 1.0);        // Atmo upper: pressure
    if (mode == 7) return clamp(data.r, 0.0, 1.0);                           // Soil: moisture
    if (mode == 8) return clamp(data.r, 0.0, 1.0);                           // Flora: density
    if (mode == 9) return clamp(data.r, 0.0, 1.0);                           // Fauna: population
    if (mode == 10) return clamp(data.a, 0.0, 1.0);                          // Reef: health
    if (mode == 11) return clamp(data.r, 0.0, 1.0);                          // Pelagic: density
    return clamp(data.r * 0.5 + 0.5, 0.0, 1.0);
}

// ── 3D Ray-march heightmap ────────────────────────────────────
// Returns UV hit position, or (-1,-1) if no hit
// hitY = world height at hit point

// Sample terrain height at UV (in world units, with exaggeration)
float worldHeight(vec2 uv) {
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return -1.0;
    float elev = texture(u_terrain, uv).r;
    // Scale: domain is 1x1 in XZ
    // Base scale: 800m peak in 20000m domain = 0.04 units (too flat)
    // Multiply by 30 * exaggeration so terrain is clearly visible
    return elev / DOMAIN_SIZE * u_cam_height * 30.0;
}

// Water surface height (sea level = 0 in world)
const float WATER_LEVEL = 0.0;

struct RayHit {
    vec2 uv;
    float height;
    bool hitTerrain;
    bool hitWater;
    float dist;
};

RayHit marchRay(vec3 ro, vec3 rd) {
    RayHit hit;
    hit.uv = vec2(-1.0);
    hit.hitTerrain = false;
    hit.hitWater = false;
    hit.dist = 0.0;

    float tMax = 8.0;     // max ray distance
    // Step size adapts to camera distance — finer when zoomed in
    float dt = max(0.0005, u_cam_dist * 0.002);
    float t = 0.0;

    // Skip ahead to near the domain bounding box to save steps
    // Domain is [-0.5, 0.5] in XZ, [-.2, .2] in Y approximately
    // Intersect ray with a sphere of radius 0.8 centered at origin
    float b = dot(ro, rd);
    float c = dot(ro, ro) - 0.8 * 0.8;
    float disc = b * b - c;
    if (disc > 0.0) {
        float tSkip = -b - sqrt(disc);
        if (tSkip > 0.0) t = tSkip * 0.9; // start just before bounding sphere
    }

    for (int i = 0; i < 500; i++) {
        vec3 p = ro + rd * t;

        // Map world XZ to UV (domain is centered at 0.5, 0.5)
        vec2 uv = p.xz + vec2(0.5);
        bool inDomain = (uv.x > -0.05 && uv.x < 1.05 && uv.y > -0.05 && uv.y < 1.05);

        // Outside domain: only check water plane (infinite ocean)
        if (!inDomain) {
            if (p.y <= WATER_LEVEL) {
                float tWater = (ro.y - WATER_LEVEL) / max(-rd.y, 0.0001);
                vec3 pw = ro + rd * tWater;
                hit.uv = pw.xz + vec2(0.5);
                hit.height = WATER_LEVEL;
                hit.hitWater = true;
                hit.dist = tWater;
                return hit;
            }
            t += dt;
            if (t > tMax) break;
            continue;
        }

        float terrainH = worldHeight(uv);

        // Hit terrain?
        if (p.y <= terrainH && terrainH > WATER_LEVEL) {
            // Binary search for precise hit
            float tLo = t - dt, tHi = t;
            for (int j = 0; j < 8; j++) {
                float tMid = (tLo + tHi) * 0.5;
                vec3 pm = ro + rd * tMid;
                vec2 um = pm.xz + vec2(0.5);
                float hm = worldHeight(um);
                if (pm.y <= hm) tHi = tMid; else tLo = tMid;
            }
            vec3 pf = ro + rd * tHi;
            hit.uv = pf.xz + vec2(0.5);
            hit.height = worldHeight(hit.uv);
            hit.hitTerrain = true;
            hit.dist = tHi;
            return hit;
        }

        // Hit water surface? (terrain is below water)
        if (p.y <= WATER_LEVEL && terrainH <= WATER_LEVEL) {
            // Find exact water intersection
            float tWater = (ro.y - WATER_LEVEL) / max(-rd.y, 0.0001);
            vec3 pw = ro + rd * tWater;
            hit.uv = pw.xz + vec2(0.5);
            hit.height = WATER_LEVEL;
            hit.hitWater = true;
            hit.dist = tWater;
            return hit;
        }

        // Adaptive step: bigger steps when far from terrain
        float gap = p.y - max(terrainH, WATER_LEVEL);
        dt = max(0.002, min(0.02, gap * 0.5));
        t += dt;
        if (t > tMax) break;
    }

    return hit;
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_resolution.x || px.y >= u_resolution.y) return;

    float aspect = float(u_resolution.x) / float(u_resolution.y);

    // ── 3D RAY-MARCHED VIEW ──────────────────────────────────
    if (u_view3d == 1 && u_display_mode == 0) {
        // Camera setup: orbit around domain center
        // Look at terrain center at its actual height (not sea level)
        vec2 targetUV = vec2(u_center.x, u_center.y);
        float targetH = worldHeight(targetUV);
        vec3 target = vec3(u_center.x - 0.5, max(targetH, 0.0), u_center.y - 0.5);
        float camX = sin(u_cam_orbit) * cos(u_cam_tilt) * u_cam_dist;
        float camY = sin(u_cam_tilt) * u_cam_dist;
        float camZ = cos(u_cam_orbit) * cos(u_cam_tilt) * u_cam_dist;
        vec3 camPos = target + vec3(camX, camY, camZ);

        // Camera basis vectors
        vec3 forward = normalize(target - camPos);
        vec3 right = normalize(cross(forward, vec3(0, 1, 0)));
        vec3 up = cross(right, forward);

        // Screen UV to ray direction
        float fov = 0.8; // field of view (radians-ish)
        vec2 screenUV = vec2(float(px.x) / float(u_resolution.x) - 0.5,
                             float(px.y) / float(u_resolution.y) - 0.5);
        // Flip Y: ImGui image is drawn with UV (0,1)→(1,0) so pixel Y=0 is bottom
        vec3 rd = normalize(forward + right * screenUV.x * aspect * fov + up * screenUV.y * fov);

        // Ray march
        RayHit hit = marchRay(camPos, rd);

        // ── DAY/NIGHT LIGHTING SETUP ────────────────────────────
        float solar3d = solarFactor(u_tick);

        // Sun orbits; height controlled by solar factor
        float sunElev = solar3d * 1.2 - 0.1;
        float timeAngle = float(u_tick) * 0.004;
        vec3 sunDir = normalize(vec3(
            cos(timeAngle) * cos(sunElev),
            sin(sunElev),
            sin(timeAngle) * cos(sunElev)
        ));
        // Moon: opposite side
        vec3 moonDir = normalize(vec3(-sunDir.x, max(0.1, -sunDir.y + 0.3), -sunDir.z));

        // Blend factors
        float dayFactor = smoothstep(0.0, 0.25, solar3d);
        float twilightFactor = smoothstep(0.0, 0.15, solar3d)
                             * (1.0 - smoothstep(0.15, 0.35, solar3d));

        // Fog color shifts with time of day
        vec3 fogColor3d = mix(vec3(0.05, 0.06, 0.1), vec3(0.6, 0.68, 0.8), dayFactor);
        fogColor3d = mix(fogColor3d, vec3(0.7, 0.5, 0.35), twilightFactor * 0.5);

)" R"(
        if (!hit.hitTerrain && !hit.hitWater) {
            // Infinite ocean: ray missed domain, intersect y=0 plane
            // Sample simulated ocean at clamped edge UV for seamless transition
            if (rd.y < -0.001 && camPos.y > 0.0) {
                float tOcean = -camPos.y / rd.y;
                vec3 oceanHitPos = camPos + rd * tOcean;
                vec2 oceanUV = oceanHitPos.xz + vec2(0.5);

                // Clamp to domain edge — this is what makes it seamless
                // The simulated ocean at the edge extends outward
                vec2 edgeUV = clamp(oceanUV, vec2(0.01), vec2(0.99));

                // Sample simulated data at edge (extends last simulated values outward)
                vec4 edgeOcean = texture(u_ocean_sfc, edgeUV);
                float edgeSST = edgeOcean.a;
                float edgeDepth = max(-texture(u_terrain, edgeUV).r, 100.0); // at least 100m deep beyond domain

                // Distance from domain edge — for gentle blend to open ocean
                float domainDist = max(0.0, max(abs(oceanUV.x - 0.5) - 0.5, abs(oceanUV.y - 0.5) - 0.5));
                float blendT = smoothstep(0.0, 0.3, domainDist); // smooth over 30% of domain width

                // Base color from depth + SST (same formula as simulated water)
                vec3 deepBlue = vec3(0.02, 0.05, 0.15);
                vec3 shallowTurq = vec3(0.1, 0.5, 0.6);
                float depthT = clamp(edgeDepth / 200.0, 0.0, 1.0);
                // Beyond domain is all deep ocean
                depthT = mix(depthT, 1.0, blendT);
                vec3 oceanColor = mix(shallowTurq, deepBlue, depthT);

                // Day/night coloring (same as simulated water lighting)
                vec3 nightWater = oceanColor * 0.15;
                oceanColor = mix(nightWater, oceanColor, dayFactor);

                // Wave texture (matches simulated style)
                float waveNoise = licHash(oceanHitPos.xz * 5.0 + float(u_tick) * 0.002);
                oceanColor += vec3(0.015) * waveNoise * dayFactor;

                // LIC streaks from edge current (extend the flow pattern)
                vec2 edgeVel = edgeOcean.rg;
                float edgeSpeed = length(edgeVel);
                float pixSz = 1.0 / (float(u_grid_res) * max(u_zoom, 0.5));
                // Only do LIC near domain (expensive)
                if (domainDist < 0.2 && edgeSpeed > 0.01) {
                    float lic = computeLIC(edgeUV, edgeVel, pixSz);
                    float licStr = clamp(edgeSpeed * 3.0, 0.0, 0.4);
                    oceanColor *= mix(1.0, lic * 1.2 + 0.4, licStr * (1.0 - blendT));
                }

                // Sun/moon glint (same as simulated water)
                vec3 glintDir = (dayFactor > 0.3) ? sunDir : moonDir;
                vec3 waterNorm = normalize(vec3(-edgeVel.x * 0.01, 1.0, -edgeVel.y * 0.01));
                vec3 halfDir2 = normalize(glintDir + normalize(-rd));
                float glint = pow(max(dot(waterNorm, halfDir2), 0.0), 128.0);
                vec3 glintCol = mix(vec3(0.15, 0.18, 0.3), vec3(1.0, 0.9, 0.7), dayFactor);
                oceanColor += glintCol * glint * mix(0.08, 0.3, dayFactor);

                // Fresnel
                float viewDot = abs(dot(normalize(-rd), vec3(0,1,0)));
                oceanColor *= 0.5 + 0.5 * viewDot;

                // Horizon fog
                float horizonFade = clamp(tOcean / 5.0, 0.0, 1.0);
                oceanColor = mix(oceanColor, fogColor3d, horizonFade * 0.6);

                imageStore(outTex, px, vec4(oceanColor, 1.0));
                return;
            }

            // Realistic tropical sky
            float skyT = clamp(rd.y * 2.0 + 0.3, 0.0, 1.0);

            // Base gradient: darker blue at zenith, lighter at horizon
            vec3 daySkyZ = vec3(0.22, 0.38, 0.75);   // zenith: deep blue
            vec3 daySkyH2 = vec3(0.55, 0.68, 0.88);  // horizon: pale blue
            vec3 nightSkyZ = vec3(0.008, 0.012, 0.035);
            vec3 nightSkyH2 = vec3(0.015, 0.02, 0.05);
            vec3 dawnSkyZ = vec3(0.45, 0.3, 0.55);   // zenith: purple
            vec3 dawnSkyH2 = vec3(0.95, 0.5, 0.25);  // horizon: orange

            vec3 skyZ = mix(nightSkyZ, daySkyZ, dayFactor);
            skyZ = mix(skyZ, dawnSkyZ, twilightFactor);
            vec3 skyH2 = mix(nightSkyH2, daySkyH2, dayFactor);
            skyH2 = mix(skyH2, dawnSkyH2, twilightFactor);
            vec3 skyColor = mix(skyH2, skyZ, skyT);

            // Horizon haze: tropical humidity creates a bright band
            float horizonBand = exp(-abs(rd.y) * 5.0);
            vec3 hazeColor = mix(vec3(0.05, 0.06, 0.1), vec3(0.7, 0.75, 0.8), dayFactor);
            hazeColor = mix(hazeColor, vec3(0.95, 0.55, 0.25), twilightFactor * 0.5);
            skyColor = mix(skyColor, hazeColor, horizonBand * 0.4);

            // Cirrus wisps in the sky (high-altitude cloud texture)
            float cirrusNoise = licHash(rd.xz * 3.0 + float(u_tick) * 0.0001);
            float cirrus2 = licHash(rd.xz * 8.0 + float(u_tick) * 0.00015 + 5.0);
            float cirrusStr = cirrusNoise * cirrus2 * 2.0;
            if (cirrusStr > 0.4 && rd.y > 0.1) {
                float ciAlpha = (cirrusStr - 0.4) * 1.5;
                ciAlpha *= clamp(rd.y * 3.0, 0.0, 1.0); // only above horizon
                vec3 ciCol = mix(vec3(0.15, 0.18, 0.25), vec3(0.9, 0.9, 0.92), dayFactor);
                skyColor = mix(skyColor, ciCol, clamp(ciAlpha * 0.3, 0.0, 0.2));
            }

            // Sun disc with realistic corona
            if (solar3d > 0.01) {
                float sunDot = max(dot(rd, sunDir), 0.0);
                // Bright core
                skyColor += vec3(1.0, 0.98, 0.9) * pow(sunDot, 512.0) * 3.0 * solar3d;
                // Inner corona (golden)
                skyColor += vec3(1.0, 0.8, 0.4) * pow(sunDot, 32.0) * 0.4 * solar3d;
                // Outer glow (diffuse atmospheric scattering)
                skyColor += vec3(0.8, 0.5, 0.2) * pow(sunDot, 4.0) * 0.08 * solar3d;
            }

            // Moon disc at night
            if (dayFactor < 0.7) {
                float moonDot = max(dot(rd, moonDir), 0.0);
                float moonBright = 1.0 - dayFactor;
                skyColor += vec3(0.8, 0.85, 1.0) * pow(moonDot, 512.0) * moonBright;
                skyColor += vec3(0.1, 0.12, 0.2) * pow(moonDot, 16.0) * 0.15 * moonBright;
            }

            // Stars at night
            if (dayFactor < 0.3) {
                float starN = licHash(rd.xz * 500.0 + rd.y * 200.0);
                float starB = (1.0 - dayFactor / 0.3) * step(0.985, starN);
                skyColor += vec3(0.8, 0.85, 1.0) * starB * 0.6;
            }

            imageStore(outTex, px, vec4(skyColor, 1.0));
            return;
        }
)" R"(
        // Get UV on terrain grid
        vec2 rawUV = hit.uv;
        vec2 uv = clamp(rawUV, vec2(0.001), vec2(0.999));
        vec4 terrain = texture(u_terrain, uv);
        float elev = terrain.r;

        // Domain edge blend: 0 = fully inside, 1 = at edge
        float edgeDist = max(max(-rawUV.x, rawUV.x - 1.0), max(-rawUV.y, rawUV.y - 1.0));
        float edgeBlend = smoothstep(-0.05, 0.02, edgeDist);
        // At the edge, force ocean look (deep water)
        if (edgeBlend > 0.0 && elev < 0.0) {
            elev = mix(elev, -500.0, edgeBlend); // deep ocean at edge
        }

        // Compute normal for lighting
        float texelSize = 1.0 / float(u_grid_res);
        float hL = worldHeight(uv - vec2(texelSize, 0));
        float hR = worldHeight(uv + vec2(texelSize, 0));
        float hD = worldHeight(uv - vec2(0, texelSize));
        float hU = worldHeight(uv + vec2(0, texelSize));
        vec3 normal = normalize(vec3(hL - hR, 2.0 * texelSize, hD - hU));

        // Day/night lighting: sun + moon blend
        float sunDiffuse = max(dot(normal, sunDir), 0.0);
        float moonDiffuse = max(dot(normal, moonDir), 0.0);
        // Lighting as vec3: warm sunlight, no blue bias on land
        // Ambient occlusion: valleys are darker (neighbors are higher on average)
        float avgNeighborH = (hL + hR + hD + hU) * 0.25;
        float selfH = worldHeight(uv);
        float ao = clamp(1.0 - (avgNeighborH - selfH) * 15.0, 0.5, 1.0);

        vec3 dayAmbient = vec3(0.25, 0.23, 0.18) * ao; // darker ambient + AO in valleys
        vec3 dayDirect = vec3(1.4, 1.2, 0.85) * sunDiffuse; // strong warm sunlight
        vec3 nightAmbient = vec3(0.1, 0.12, 0.18); // cool moonlight ambient
        vec3 nightDirect = vec3(0.15, 0.2, 0.3) * moonDiffuse; // blue moonlight
        vec3 lightColor = mix(nightAmbient + nightDirect, dayAmbient + dayDirect, dayFactor);
        float lighting = (lightColor.r + lightColor.g + lightColor.b) / 3.0;

        // Read simulation layers at hit point
        vec4 oceanSfc = texture(u_ocean_sfc, uv);
        vec4 floraData = texture(u_flora_layer, uv);
        vec4 reefData = texture(u_reef_layer, uv);
        vec4 atmoMid = texture(u_atmo_mid_layer, uv);
        vec4 soilData = texture(u_soil_layer, uv);
        float cloudDensity = atmoMid.a;
        float floraDensity = floraData.r;
        float floraType = floraData.g;
        float floraHealth = floraData.a;
        float coralCover = reefData.r;
        float reefHealth = reefData.a;

        vec3 color;

        // Use actual elevation to decide water vs land (not hit flags)
        // This handles edge cases where ray march misclassifies beach cells
        bool isWaterCell = (elev < 0.0);

        if (isWaterCell) {
            // Water surface
            float depth = -elev;
            float sst = oceanSfc.a;

            // Multi-band water color from depth — more variation
            vec3 reefFlat = vec3(0.15, 0.65, 0.7);     // very shallow: bright turquoise
            vec3 shelfEdge = vec3(0.05, 0.35, 0.55);   // shelf edge: medium blue
            vec3 openOcean = vec3(0.02, 0.12, 0.35);   // open ocean: deep blue
            vec3 abyss = vec3(0.01, 0.03, 0.1);        // deep: near black

            if (depth < 10.0) {
                color = mix(reefFlat, shelfEdge, depth / 10.0);
            } else if (depth < 50.0) {
                color = mix(shelfEdge, openOcean, (depth - 10.0) / 40.0);
            } else if (depth < 500.0) {
                color = mix(openOcean, abyss, (depth - 50.0) / 450.0);
            } else {
                color = abyss;
            }

            // ── Detailed reef and seabed rendering ─────────────
            if (depth < 20.0) {
                float transparency = clamp(1.0 - depth / 20.0, 0.0, 0.8);
                float algaeCover = reefData.g;
                float invertDensity = reefData.b;

)" R"(
                // Sandy seabed with caustic light patterns
                vec3 seabed = vec3(0.65, 0.6, 0.45);
                float sandTexture = licHash(uv * 180.0) * 0.15;
                seabed *= 0.9 + sandTexture;

                // Caustics: dancing light from wave refraction (visible in shallow sunlit water)
                if (depth < 12.0 && dayFactor > 0.3) {
                    float timeF = float(u_tick) * 0.02;
                    // Two overlapping caustic patterns at different speeds/scales
                    float c1 = sin(uv.x * 300.0 + timeF * 1.3) * sin(uv.y * 250.0 + timeF * 0.9);
                    float c2 = sin(uv.x * 180.0 - timeF * 0.7 + 2.0) * sin(uv.y * 220.0 + timeF * 1.1 + 1.5);
                    float caustic = (c1 + c2) * 0.5 + 0.5; // 0 to 1
                    caustic = caustic * caustic; // sharpen
                    float causticStrength = clamp((12.0 - depth) / 12.0, 0.0, 1.0) * dayFactor * 0.3;
                    seabed += vec3(0.15, 0.18, 0.1) * caustic * causticStrength;
                }

                // Sand ripples in shallow water
                if (depth < 5.0) {
                    float ripple = sin(uv.x * 600.0 + uv.y * 200.0) * 0.5 + 0.5;
                    seabed *= 0.95 + 0.1 * ripple;
                }

                // Seagrass beds: green patches on shallow sand
                if (algaeCover > 0.1 && coralCover < 0.15 && depth > 2.0 && depth < 12.0) {
                    vec3 seagrass = vec3(0.15, 0.4, 0.12);
                    float grassNoise = licHash(uv * 100.0 + 5.5);
                    seagrass *= 0.7 + 0.6 * grassNoise; // blade texture
                    seabed = mix(seabed, seagrass, clamp(algaeCover * 2.0, 0.0, 0.7));
                }

                // Coral: different morphology colors
                if (coralCover > 0.05) {
                    float waveH = abs(oceanSfc.b);
                    // Branching coral (calm water): pink/orange
                    vec3 branchingCol = vec3(0.85, 0.45, 0.35); // pink-orange
                    // Massive coral (wavy water): brown/yellow
                    vec3 massiveCol = vec3(0.7, 0.55, 0.25); // golden-brown
                    // Encrusting coral: purple
                    vec3 encrustCol = vec3(0.5, 0.3, 0.55); // purple

                    // Mix based on wave exposure
                    float waveFactor = clamp(waveH * 2.0, 0.0, 1.0);
                    vec3 coralCol = mix(branchingCol, massiveCol, waveFactor);

                    // Add encrusting on steep areas
                    float slopeVal = texture(u_terrain, uv).b;
                    coralCol = mix(coralCol, encrustCol, clamp(slopeVal * 0.5, 0.0, 0.3));

                    // ── Procedural coral heads (zoom-dependent) ──
                    float coralDetail = clamp((0.3 - u_cam_dist) / 0.25, 0.0, 1.0);

                    if (coralDetail > 0.1) {
                        // Cell-based coral head placement
                        float coralScale = 800.0;
                        vec2 cCellUV = uv * coralScale;
                        vec2 cCellID = floor(cCellUV);
                        vec2 cCellFrac = fract(cCellUV);

                        float cMinDist = 10.0;
                        float cRand = 0.0;
                        vec2 cOffset = vec2(0.0);
                        for (int cdy = -1; cdy <= 1; cdy++) {
                            for (int cdx = -1; cdx <= 1; cdx++) {
                                vec2 cn = cCellID + vec2(float(cdx), float(cdy));
                                vec2 cPos = vec2(licHash(cn * 0.531 + 0.2), licHash(cn * 0.531 + 8.1));
                                vec2 cd2 = cPos + vec2(float(cdx), float(cdy)) - cCellFrac;
                                float dd = length(cd2);
                                if (dd < cMinDist) { cMinDist = dd; cRand = licHash(cn * 0.531 + 5.5); cOffset = cd2; }
                            }
                        }

                        float coralPresent = step(1.0 - coralCover * 1.5, cRand * 0.8);
                        if (coralPresent > 0.5 && cMinDist < 0.45) {
                            float headDist = cMinDist / 0.4;

                            // Coral type by random: brain, branching, table, soft
                            vec3 headCol = coralCol;
                            if (cRand < 0.25) {
                                // Brain coral: concentric ring pattern
                                float rings = sin(cMinDist * 40.0 + cRand * 20.0) * 0.5 + 0.5;
                                headCol = mix(vec3(0.6, 0.4, 0.3), vec3(0.8, 0.6, 0.4), rings);
                            } else if (cRand < 0.5) {
                                // Branching coral: radiating lines
                                float brAngle = atan(cOffset.y, cOffset.x);
                                float branches = sin(brAngle * 8.0) * 0.5 + 0.5;
                                headCol = mix(vec3(0.7, 0.35, 0.4), vec3(0.9, 0.5, 0.45), branches);
                            } else if (cRand < 0.75) {
                                // Table coral: flat disc
                                headCol = mix(vec3(0.5, 0.35, 0.25), vec3(0.65, 0.5, 0.35), headDist);
                            } else {
                                // Soft coral: purple/pink, fuzzy edges
                                float fuzz = licHash(uv * 3000.0);
                                headCol = mix(vec3(0.6, 0.3, 0.5), vec3(0.8, 0.5, 0.7), fuzz);
                            }

                            // Crown shape: center bright, edge dark
                            headCol *= 0.6 + 0.5 * (1.0 - headDist * headDist);

                            // Bleaching on individual heads
                            if (reefHealth < 0.4) {
                                vec3 bleached = vec3(0.92, 0.9, 0.85);
                                headCol = mix(headCol, bleached, (1.0 - reefHealth / 0.4) * 0.8);
                            }

                            coralCol = mix(coralCol, headCol, coralDetail);
                        } else {
                            // Sand between coral heads
                            float sandRipple = sin(uv.x * 1500.0 + uv.y * 800.0) * 0.05;
                            coralCol = mix(coralCol, seabed + sandRipple, coralDetail * 0.5);
                        }
                    } else {
                        // Far view: simple texture
                        float polyp1 = licHash(uv * 250.0);
                        float polyp2 = licHash(uv * 80.0 + 3.3);
                        coralCol *= 0.7 + 0.5 * polyp1 * 0.6 + 0.3 * polyp2;
                    }

                    // Bleached coral (far view)
                    if (reefHealth < 0.4 && coralDetail < 0.1) {
                        vec3 bleached = vec3(0.9, 0.88, 0.82);
                        coralCol = mix(coralCol, bleached, (1.0 - reefHealth / 0.4) * 0.7);
                    }

                    seabed = mix(seabed, coralCol, clamp(coralCover, 0.0, 0.9));
                }

                // Fish schools: tiny bright sparkles over healthy reef
                if (invertDensity > 0.3 && reefHealth > 0.5) {
                    float fishNoise = licHash(uv * 300.0 + float(u_tick) * 0.05);
                    if (fishNoise > 0.92) {
                        vec3 fishCol = vec3(0.9, 0.8, 0.3); // yellow flash
                        seabed = mix(seabed, fishCol, 0.4);
                    }
                }

                // Depth-darken seabed
                seabed *= 0.4 + 0.6 * transparency;
                color = mix(color, seabed, transparency);

                // Surf/white water at reef edge and coastline
                if (depth < 3.0) {
                    float coastDist = texture(u_terrain, uv).a;
                    float waveH = abs(oceanSfc.b);
                    // Breaking waves: white foam at very shallow water
                    float surfIntensity = clamp((3.0 - depth) / 3.0, 0.0, 1.0);
                    surfIntensity *= clamp(waveH * 2.0 + 0.3, 0.0, 1.0);
                    // Animated foam pattern
                    float foamNoise = licHash(uv * 500.0 + float(u_tick) * 0.03);
                    surfIntensity *= (0.5 + foamNoise * 0.7);
                    color = mix(color, vec3(0.9, 0.95, 1.0), surfIntensity * 0.6);
                }
            }

            // ── Sediment plume where rivers meet ocean ──
            // Sample nearby land soil for sediment discharge
            // Check neighbors for land cells with high sediment (river mouths)
            {
                float plumeStr = 0.0;
                float texSz = 1.0 / float(u_grid_res);
                for (int pdy = -2; pdy <= 2; pdy++) {
                    for (int pdx = -2; pdx <= 2; pdx++) {
                        vec2 nbrUV = uv + vec2(float(pdx), float(pdy)) * texSz;
                        if (nbrUV.x < 0.0 || nbrUV.x > 1.0 || nbrUV.y < 0.0 || nbrUV.y > 1.0) continue;
                        float nbrElev = texture(u_terrain, nbrUV).r;
                        if (nbrElev >= 0.0) {
                            // Land neighbor -- check its sediment (flow accumulation)
                            vec4 nbrSoil = texture(u_soil_layer, nbrUV);
                            float nbrSed = nbrSoil.a;
                            float nbrMoist = nbrSoil.r;
                            if (nbrSed > 0.25 && nbrMoist > 0.3) {
                                float dist = length(vec2(float(pdx), float(pdy)));
                                float falloff = 1.0 / (1.0 + dist);
                                plumeStr += nbrSed * falloff;
                            }
                        }
                    }
                }
                // Also check sediment at the water cell itself (carried from land by advection)
                float localSed = soilData.a;
                plumeStr += localSed * 2.0;

                if (plumeStr > 0.05 && depth < 50.0) {
                    // Brown sediment plume, stronger in shallows
                    float depthFade = clamp(1.0 - depth / 50.0, 0.0, 1.0);
                    float plumeAlpha = clamp(plumeStr * depthFade * 0.4, 0.0, 0.6);
                    vec3 plumeColor = mix(vec3(0.45, 0.35, 0.18), vec3(0.6, 0.45, 0.2), licHash(uv * 60.0));
                    color = mix(color, plumeColor, plumeAlpha);
                }
            }

            // ── Realistic water surface: Fresnel + specular + subsurface ──
            vec3 hitWorldPos = vec3(hit.uv.x - 0.5, hit.height, hit.uv.y - 0.5);
            vec3 viewDir = normalize(camPos - hitWorldPos);

            // Wave-perturbed water normal
            float waveNx = licHash(uv * 400.0 + float(u_tick) * 0.01) - 0.5;
            float waveNz = licHash(uv * 400.0 + float(u_tick) * 0.01 + 5.5) - 0.5;
            vec3 waterN = normalize(vec3(waveNx * 0.25, 1.0, waveNz * 0.25));

            // Fresnel (Schlick approximation): reflective at grazing angles
            float cosTheta = max(dot(viewDir, waterN), 0.0);
            float F0 = 0.02; // water refractive index
            float fresnel = F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);

            // Reflected sky color at this angle
            vec3 reflDir = reflect(-viewDir, waterN);
            float reflSkyT = clamp(reflDir.y * 2.0 + 0.3, 0.0, 1.0);
            vec3 reflSky = mix(vec3(0.55, 0.68, 0.88), vec3(0.22, 0.38, 0.75), reflSkyT) * dayFactor;
            reflSky += vec3(0.03, 0.04, 0.06) * (1.0 - dayFactor); // night reflection

            // Subsurface scattering: light penetrates and comes back green-blue
            float sss = clamp(1.0 - depth / 30.0, 0.0, 0.5) * dayFactor;
            vec3 subsurfaceCol = vec3(0.05, 0.25, 0.2); // green-blue glow

            // Combine: fresnel blend between refracted (water color) and reflected (sky)
            color = mix(color, reflSky, fresnel) + subsurfaceCol * sss;

            // Specular sun/moon sparkle
            vec3 lightDir = (dayFactor > 0.3) ? sunDir : moonDir;
            vec3 halfDir = normalize(lightDir + viewDir);
            float spec = pow(max(dot(waterN, halfDir), 0.0), 64.0);
            float specBright = mix(0.1, 0.7, dayFactor);
            color += vec3(1.0, 0.95, 0.85) * spec * specBright;

            color *= lightColor;
        } else {
            // Land surface
            if (elev < 3.0) {
                // Wet beach near waterline
                vec3 wetSand = vec3(0.55, 0.48, 0.35);
                float sandN = licHash(uv * 250.0);
                color = wetSand * (0.85 + 0.3 * sandN);
            } else if (elev < 8.0) {
                // Dry beach with shells and debris
                vec3 drySand = vec3(0.88, 0.82, 0.6);
                float sandN = licHash(uv * 200.0);
                float shellN = licHash(uv * 500.0);
                color = drySand * (0.9 + 0.2 * sandN);
                if (shellN > 0.9) color = mix(color, vec3(0.95, 0.92, 0.85), 0.3); // shells
            } else {
                float t = clamp((elev - 8.0) / 800.0, 0.0, 1.0);
                vec3 lowland = vec3(0.3, 0.5, 0.15);
                vec3 highland = vec3(0.45, 0.38, 0.25);
                vec3 rockPeak = vec3(0.55, 0.52, 0.48);
                vec3 snow = vec3(0.9, 0.9, 0.93);

                if (t < 0.5) color = mix(lowland, highland, t / 0.5);
                else if (t < 0.85) color = mix(highland, rockPeak, (t - 0.5) / 0.35);
                else color = mix(rockPeak, snow, (t - 0.85) / 0.15);

                // Rock outcrops on steep terrain
                // Rock outcrops on steep terrain
                float slopeHere = texture(u_terrain, uv).b;
                if (slopeHere > 0.4) {
                    vec3 rockCol = vec3(0.45, 0.4, 0.35);
                    float rockN = licHash(uv * 150.0);
                    float rockN2 = licHash(uv * 50.0 + 2.2);
                    rockCol *= 0.7 + 0.3 * rockN + 0.2 * rockN2; // layered rock texture
                    // Cliff face striations
                    float strata = sin(elev * 0.3 + licHash(uv * 20.0) * 10.0) * 0.1;
                    rockCol += strata;
                    float rockBlend = clamp((slopeHere - 0.4) * 2.5, 0.0, 0.85);
                    color = mix(color, rockCol, rockBlend);
                }

                // Cliff edge darkening: steep slope transitions create visual depth
                float edgeDark = clamp(slopeHere * 1.5, 0.0, 0.3);
                color *= 1.0 - edgeDark * 0.3;

                // Elevation contour hints (subtle)
                float contour = fract(elev / 100.0);
                if (contour < 0.03 || contour > 0.97) {
                    color *= 0.9; // subtle darkening at 100m contour intervals
                }
            }

)" R"(
            // ── Procedural detail: zoom-dependent ────────────────
            // closeDetail: 0 at far zoom, 1 at very close
            float closeDetail = clamp((0.3 - u_cam_dist) / 0.25, 0.0, 1.0);

            // ── Detailed vegetation rendering ────────────────────
            if (floraDensity > 0.01) {
                float canopy = floraData.b;
                float baseType = floor(floraType);
                float succession = fract(floraType) * 3.0; // 0=pioneer, 1=intermediate, 2=climax

                // Rich saturated color palette — boosted greens for visibility
                vec3 vegColor;
                vec3 highlightCol;
                if (baseType < 0.5) {
                    vegColor = vec3(0.45, 0.7, 0.25);       // strand: bright lime
                    highlightCol = vec3(0.65, 0.85, 0.35);
                } else if (baseType < 1.5) {
                    vegColor = vec3(0.08, 0.4, 0.12);        // mangrove: rich dark green
                    highlightCol = vec3(0.15, 0.55, 0.2);
                } else if (baseType < 2.5) {
                    vegColor = vec3(0.12, 0.55, 0.22);       // wetland: emerald
                    highlightCol = vec3(0.2, 0.7, 0.3);
                } else if (baseType < 3.5) {
                    vegColor = vec3(0.03, 0.35, 0.04);       // rainforest: deep lush green
                    highlightCol = vec3(0.1, 0.55, 0.1);
                } else if (baseType < 4.5) {
                    vegColor = vec3(0.06, 0.42, 0.15);       // cloud forest: jade green
                    highlightCol = vec3(0.15, 0.6, 0.25);
                } else if (floraType > 5.3) {
                    vegColor = vec3(0.4, 0.55, 0.08);        // invasive: yellow-green
                    highlightCol = vec3(0.55, 0.65, 0.12);
                } else {
                    vegColor = vec3(0.35, 0.42, 0.15);       // scrub: olive with more green
                    highlightCol = vec3(0.5, 0.55, 0.22);
                }

                // ── Multi-scale canopy texture ──
                // Large-scale patches (forest/clearing boundary)
                float patchNoise = licHash(uv * 15.0 + 1.1) * 0.3;
                // Medium-scale tree clusters
                float cluster = licHash(uv * 50.0) * 0.4;
                // Individual tree crowns
                float crown = licHash(uv * 150.0);
                // Fine leaf texture
                float leaf = licHash(uv * 400.0) * 0.2;

                // Combine: darker in gaps, lighter on crown tops
                float canopyTexture = patchNoise + cluster * 0.5 + crown * 0.3 + leaf;
                canopyTexture = clamp(canopyTexture * 0.8, 0.0, 1.0);

                // Mix base and highlight based on texture
                vegColor = mix(vegColor * 0.7, highlightCol, canopyTexture * 0.5);

                // ── Procedural individual trees (when zoomed close) ──
                if (closeDetail > 0.1) {
                    // Cell-based tree placement: each grid cell gets a tree
                    float treeScale = 600.0; // tree spacing in UV units
                    vec2 cellUV = uv * treeScale;
                    vec2 cellID = floor(cellUV);
                    vec2 cellFrac = fract(cellUV);

                    // Find nearest tree center (check 3x3 neighborhood)
                    float minDist = 10.0;
                    vec2 nearestOffset = vec2(0.0);
                    float nearestRand = 0.0;
                    for (int dy = -1; dy <= 1; dy++) {
                        for (int dx = -1; dx <= 1; dx++) {
                            vec2 neighbor = cellID + vec2(float(dx), float(dy));
                            // Jitter tree position within cell
                            vec2 treePos = vec2(
                                licHash(neighbor * 0.731 + 0.1),
                                licHash(neighbor * 0.731 + 7.3)
                            );
                            vec2 diff = treePos + vec2(float(dx), float(dy)) - cellFrac;
                            float d = length(diff);
                            if (d < minDist) {
                                minDist = d;
                                nearestOffset = diff;
                                nearestRand = licHash(neighbor * 0.731 + 3.7);
                            }
                        }
                    }

                    // Tree exists if density is high enough
                    float treePresent = step(1.0 - floraDensity, nearestRand * 0.7);

                    if (treePresent > 0.5) {
                        float treeRadius = 0.35 + nearestRand * 0.15; // crown radius varies
                        float trunkRadius = 0.06;
                        float distFromCenter = minDist / treeRadius;

                        if (distFromCenter < 1.0) {
                            // Inside tree crown
                            // Crown shape: darker at edges, lighter at center-top
                            float crownShape = 1.0 - distFromCenter * distFromCenter;
                            // Leaf clumps within crown
                            float leafClump = licHash(nearestOffset * 50.0 + uv * 2000.0);
                            float leafDetail2 = licHash(uv * 5000.0);

                            // Per-tree color variation
                            float treeHue = nearestRand * 0.2 - 0.1;
                            vec3 treeColor = vegColor;
                            treeColor.r += treeHue * 0.5;
                            treeColor.g += treeHue * 0.2;

                            // Crown: lighter at top, darker underneath
                            treeColor *= 0.6 + 0.5 * crownShape;
                            // Leaf texture
                            treeColor *= 0.8 + 0.4 * leafClump;

                            // Palm trees for strand/mangrove
                            if (baseType < 1.5) {
                                // Frond pattern: radial lines from center
                                float frondAngle = atan(nearestOffset.y, nearestOffset.x);
                                float frond = sin(frondAngle * 7.0 + nearestRand * 6.28) * 0.5 + 0.5;
                                treeColor *= 0.7 + 0.4 * frond;
                            }

                            vegColor = mix(vegColor, treeColor, closeDetail);
                        } else if (distFromCenter < 1.1) {
                            // Crown edge: subtle dark outline
                            vegColor = mix(vegColor, vegColor * 0.6, closeDetail * 0.5);
                        }

                        // Trunk visible as dark spot at center (very close zoom)
                        if (minDist < trunkRadius && closeDetail > 0.5) {
                            vec3 trunkCol = vec3(0.3, 0.2, 0.12); // brown bark
                            trunkCol *= 0.8 + 0.4 * licHash(uv * 3000.0); // bark texture
                            vegColor = mix(vegColor, trunkCol, closeDetail);
                        }
                    } else {
                        // Gap between trees: show ground/understory
                        if (closeDetail > 0.5) {
                            vec3 groundCol = mix(color * 0.6, vec3(0.2, 0.15, 0.08), 0.3);
                            // Fallen leaves
                            float leafLitter = licHash(uv * 1000.0);
                            groundCol = mix(groundCol, vec3(0.4, 0.3, 0.1), leafLitter * 0.3);
                            vegColor = mix(vegColor, groundCol, closeDetail * 0.6);
                        }
                    }
                }

                // Emergent trees: occasional bright crowns poking above canopy
                if (canopy > 0.6 && crown > 0.85) {
                    vegColor = mix(vegColor, highlightCol * 1.3, 0.4);
                }

                // Succession stage affects appearance
                if (succession < 0.5) {
                    // Pioneer: sparse, lighter, more ground visible
                    vegColor = mix(vegColor, vec3(0.4, 0.5, 0.2), 0.2);
                } else if (succession > 1.8) {
                    // Climax: dark, dense, towering canopy
                    vegColor *= 0.85; // darker mature forest
                }

                // Fire scars: recently burned areas are black/brown
                if (floraHealth < 0.15 && floraDensity < 0.1) {
                    vec3 charred = vec3(0.12, 0.08, 0.05); // charcoal
                    float charNoise = licHash(uv * 80.0 + 9.9);
                    charred *= 0.7 + 0.6 * charNoise; // patchy burn
                    vegColor = mix(charred, vegColor, clamp(floraHealth / 0.15, 0.0, 1.0));
                }

                // Flowering: seasonal color bursts (near zero-crossing of phenology)
                float season = sin(float(u_tick) * 2.0 * 3.14159 / 10000.0);
                if (abs(season) < 0.15 && floraHealth > 0.6) {
                    float flowerNoise = licHash(uv * 200.0 + float(u_tick) * 0.001);
                    if (flowerNoise > 0.8) {
                        // Tropical flowers: red, yellow, white
                        vec3 flowerCol = (flowerNoise > 0.93) ? vec3(0.9, 0.2, 0.2) :
                                         (flowerNoise > 0.87) ? vec3(0.95, 0.8, 0.2) :
                                                                 vec3(0.95, 0.9, 0.85);
                        vegColor = mix(vegColor, flowerCol, 0.3);
                    }
                }

                // Darker understory visible in gaps
                vec3 understory = color * 0.4;
                float canopyCover = clamp(floraDensity * 2.0 * (0.4 + canopy), 0.0, 0.92);

                // Canopy normal perturbation for 3D crown bumps
                vec3 canopyNormal = normal;
                if (canopy > 0.1) {
                    float bx = licHash(uv * 150.0 + 0.5) - 0.5;
                    float bz = licHash(uv * 150.0 + 3.3) - 0.5;
                    canopyNormal = normalize(normal + vec3(bx, 0, bz) * canopy * 1.0);
                }
                float canopyDiffuse = max(dot(canopyNormal, sunDir), 0.0);
                vec3 canopyLight = dayAmbient * 0.8 + dayDirect * canopyDiffuse;
                canopyLight = mix(nightAmbient + nightDirect * moonDiffuse, canopyLight, dayFactor);
                vegColor *= canopyLight;

                // Health: unhealthy = desaturated, yellowing
                if (floraHealth < 0.6) {
                    float healthT = clamp(floraHealth / 0.6, 0.0, 1.0);
                    vec3 sickCol = vec3(0.45, 0.4, 0.2); // yellow-brown
                    vegColor = mix(sickCol, vegColor, healthT);
                }

                // Lush forest near rivers (extra green)
                float soilSed = soilData.a;
                if (soilSed > 0.15) {
                    vegColor = mix(vegColor, vegColor * vec3(0.8, 1.2, 0.8), clamp(soilSed, 0.0, 0.2));
                }

                color = mix(understory, vegColor, canopyCover);
            }

            // ── River channels ──
            // Soil channel A = accumulated flow (sediment/drainage)
            // Soil channel R = moisture. River where both are high.
            float soilSediment3d = soilData.a;
            float soilMoist3d = soilData.r;
            if (soilSediment3d > 0.25 && soilMoist3d > 0.3) {
                // River intensity based on flow accumulation
                float riverStr = clamp((soilSediment3d - 0.25) * 3.0, 0.0, 1.0);
                // Darker, bluer water for stronger rivers
                vec3 riverColor = mix(vec3(0.15, 0.30, 0.42), vec3(0.08, 0.18, 0.35), riverStr);
                // Slight animation shimmer
                riverColor += vec3(0.02) * licHash(uv * 150.0 + float(u_tick) * 0.01);
                color = mix(color, riverColor, clamp(riverStr * 0.85, 0.0, 0.85));
            }

            // Soil moisture
            float soilM = soilData.r;
            if (soilM > 0.1) color *= mix(1.0, 0.8, clamp(soilM, 0.0, 0.2));

            color *= lightColor; // colored lighting preserves green hues
            color *= 0.95 + 0.1 * licHash(uv * 300.0); // micro texture
        }

)" R"(
        // Dawn/dusk color temperature tint on surfaces
        if (twilightFactor > 0.01) {
            color = mix(color, color * vec3(1.15, 0.85, 0.7), twilightFactor * 0.35);
        }

        // Very subtle night blue shift — only in deep night
        if (dayFactor < 0.15) {
            vec3 moonTint = color * vec3(0.85, 0.9, 1.0); // barely noticeable blue shift
            color = mix(color, moonTint, (1.0 - dayFactor / 0.15) * 0.2);
        }

        // Cloud shadow on surface — subtle, only visible for dense clouds
        if (cloudDensity > 0.1) {
            float shadowStr = cloudDensity * cloudDensity * 0.3; // quadratic = light shadows
            color *= 1.0 - clamp(shadowStr, 0.0, 0.15);
        }

        // Distance fog — very subtle, only at far distances
        float fogT = clamp((hit.dist - 1.5) / 5.0, 0.0, 0.25); // starts beyond 1.5 units, max 25%
        if (fogT > 0.0) color = mix(color, fogColor3d, fogT);

)" R"(
        // ── VALLEY FOG at dawn ──────────────────────────────────
        // Translucent fog in low-elevation areas where humidity is high
        float fogBaseH = 0.0;
        float fogTopH = 100.0 / DOMAIN_SIZE * u_cam_height * 30.0;

        if (solar3d < 0.35 && rd.y != 0.0) {
            float tFogEntry = (fogBaseH - camPos.y) / rd.y;
            float tFogExit  = (fogTopH - camPos.y) / rd.y;
            if (tFogEntry > tFogExit) { float tmp = tFogEntry; tFogEntry = tFogExit; tFogExit = tmp; }
            tFogEntry = max(tFogEntry, 0.0);
            tFogExit  = min(tFogExit, hit.dist);

            if (tFogExit > tFogEntry) {
                float fogAccum = 0.0;
                int fogSteps = 6;
                float fogDts = (tFogExit - tFogEntry) / float(fogSteps);
                for (int fi = 0; fi < fogSteps; fi++) {
                    float tf = tFogEntry + (float(fi) + 0.5) * fogDts;
                    vec3 fp = camPos + rd * tf;
                    vec2 fuv = fp.xz + vec2(0.5);
                    if (fuv.x > 0.0 && fuv.x < 1.0 && fuv.y > 0.0 && fuv.y < 1.0) {
                        float humid = texture(u_atmo_sfc, fuv).b;
                        float fogElev = texture(u_terrain, fuv).r;
                        if (humid > 0.5 && fogElev >= 0.0 && fogElev < 100.0) {
                            float humidStr = clamp((humid - 0.5) * 2.0, 0.0, 1.0);
                            float elevStr = 1.0 - clamp(fogElev / 100.0, 0.0, 1.0);
                            float dawnStr = 1.0 - clamp(solar3d / 0.35, 0.0, 1.0);
                            float fn = licHash(fuv * 12.0 + fp.y * 30.0 + float(u_tick) * 0.0003);
                            float fogDen = humidStr * elevStr * dawnStr * (0.4 + 0.6 * fn);
                            fogAccum += fogDen * fogDts * 20.0;
                        }
                    }
                }
                fogAccum = clamp(fogAccum, 0.0, 0.7);
                vec3 valleyFogCol = mix(vec3(0.7, 0.72, 0.78), vec3(0.85, 0.82, 0.75), twilightFactor);
                color = mix(color, valleyFogCol, fogAccum);
            }
        }

        // ── REALISTIC VOLUMETRIC CLOUDS ──────────────────────
        float hs = u_cam_height * 30.0;
        float mToWorld = hs / (DOMAIN_SIZE * u_cam_height);

        // FBM cloud noise: multi-octave for billowy shapes
        // (can't call the preamble's fbm since it's not in this shader scope)
        // Inline 3-octave FBM using licHash as base
        // Uses 3D position for true volumetric shape

        if (rd.y != 0.0) {
            float layerBases[3] = float[3](20.0 * mToWorld, 200.0 * mToWorld, 800.0 * mToWorld);
            float layerTops[3]  = float[3](250.0 * mToWorld, 700.0 * mToWorld, 1500.0 * mToWorld);
            int layerSteps[3] = int[3](12, 10, 6);

            for (int layer = 0; layer < 3; layer++) {
                float cBase = layerBases[layer];
                float cTop  = layerTops[layer];
                float tEntry = (cBase - camPos.y) / rd.y;
                float tExit  = (cTop - camPos.y) / rd.y;
                if (tEntry > tExit) { float tmp = tEntry; tEntry = tExit; tExit = tmp; }
                tEntry = max(tEntry, 0.0);
                tExit  = min(tExit, hit.dist);

                if (tExit > tEntry && tExit > 0.0) {
                    vec3 cloudAccumCol = vec3(0.0);
                    float cloudAccumAlpha = 0.0;
                    int steps = layerSteps[layer];
                    float cdt = (tExit - tEntry) / float(steps);

                    for (int ci = 0; ci < steps; ci++) {
                        float tc = tEntry + (float(ci) + 0.5) * cdt;
                        vec3 cp = camPos + rd * tc;
                        vec2 cuv = clamp(cp.xz + vec2(0.5), vec2(0.01), vec2(0.99));

                        float terrH = worldHeight(cuv);
                        if (cp.y < terrH) continue;
                        float aboveTerrain = cp.y - max(terrH, 0.0);

                        // Base cloud density from simulation
                        float cd = 0.0;
                        if (layer == 0) {
                            float h = texture(u_atmo_sfc, cuv).b;
                            cd = max(0.0, h - 0.6) * 2.0;
                            cd *= 1.0 + 1.0 / (1.0 + aboveTerrain * 30.0);
                        } else if (layer == 1) {
                            cd = texture(u_atmo_mid_layer, cuv).a;
                            if (terrH > 0.0) cd *= 1.5;
                        } else {
                            cd = texture(u_terrain, cuv).b * 0.1;
                        }

                        if (cd < 0.01) continue;

                        // ── Multi-octave 3D cloud noise for billowy shapes ──
                        // Wind-driven distortion: stretch clouds along wind direction
                        vec4 atmoW = texture(u_atmo_sfc, cuv);
                        vec2 windDir = atmoW.rg * 0.0001 * float(u_tick); // drift with wind
                        vec3 noisePos = vec3(cuv + windDir, cp.y * 15.0);

                        // 4 octaves of noise for cloud shape
                        float n = 0.0;
                        float amp = 0.5;
                        float freq = 6.0;
                        for (int oct = 0; oct < 4; oct++) {
                            n += amp * licHash(noisePos.xz * freq + noisePos.y * freq * 0.7 + float(oct) * 7.7);
                            freq *= 2.1;
                            amp *= 0.45;
                        }

                        // Shape: cloud density * noise, threshold to create gaps
                        float shaped = cd * (n * 1.5 - 0.25);
                        shaped = max(0.0, shaped);

                        // Vertical shape: denser in middle of layer, wispy at edges
                        float layerPos = (cp.y - cBase) / max(cTop - cBase, 0.001);
                        float vertShape = 4.0 * layerPos * (1.0 - layerPos); // parabola: 0 at base/top, 1 at middle
                        shaped *= vertShape;

                        if (shaped < 0.005) continue;

                        // ── Cloud lighting ──
                        // Self-shadowing: estimate light through cloud above this point
                        float heightInCloud = layerPos;
                        float lightAmount = 0.3 + 0.7 * heightInCloud; // bottom=dark, top=bright

                        // Sun-facing side brighter
                        float sunFacing = max(dot(normalize(vec3(cuv.x - 0.5, cp.y, cuv.y - 0.5)), sunDir), 0.0);
                        lightAmount += sunFacing * 0.3;

                        // Cloud color with lighting
                        vec3 litCloud = vec3(0.95, 0.94, 0.92) * lightAmount * dayFactor; // bright sunlit top
                        vec3 darkCloud = vec3(0.35, 0.38, 0.45) * dayFactor;              // shadowed underside
                        vec3 sampleCol = mix(darkCloud, litCloud, lightAmount);

                        // Dawn/dusk: warm rim lighting
                        if (twilightFactor > 0.05) {
                            vec3 warmRim = vec3(0.95, 0.6, 0.35) * twilightFactor * lightAmount;
                            sampleCol += warmRim * 0.5;
                        }

                        // Night: dim blue
                        if (dayFactor < 0.3) {
                            sampleCol = mix(vec3(0.06, 0.08, 0.12), sampleCol, dayFactor / 0.3);
                        }

                        // Accumulate with front-to-back alpha blending
                        float stepAlpha = shaped * cdt * 4.0;
                        stepAlpha = clamp(stepAlpha, 0.0, 0.15); // limit per-step contribution
                        cloudAccumCol += sampleCol * stepAlpha * (1.0 - cloudAccumAlpha);
                        cloudAccumAlpha += stepAlpha * (1.0 - cloudAccumAlpha);

                        if (cloudAccumAlpha > 0.85) break; // early out when opaque
                    }

                    // Layer opacity caps
                    if (layer == 0) cloudAccumAlpha *= 0.4;  // mist: subtle
                    if (layer == 2) cloudAccumAlpha *= 0.25; // cirrus: thin
                    cloudAccumAlpha = min(cloudAccumAlpha, 0.7);

                    if (cloudAccumAlpha > 0.005) {
                        color = color * (1.0 - cloudAccumAlpha) + cloudAccumCol;
                    }
                }
            }
        }

        // ── POST-PROCESSING: Tone mapping + color grading ──
        // Filmic tone curve (ACES approximation): lifts shadows, compresses highlights
        vec3 mapped = (color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14);
        mapped = clamp(mapped, 0.0, 1.0);

        // Slight saturation boost for tropical vibrancy
        float lum = dot(mapped, vec3(0.299, 0.587, 0.114));
        mapped = mix(vec3(lum), mapped, 1.2); // 20% saturation boost
        mapped = clamp(mapped, 0.0, 1.0);

        // Vignette: subtle darkening at edges
        vec2 screenCenter = vec2(float(px.x) / float(u_resolution.x) - 0.5,
                                  float(px.y) / float(u_resolution.y) - 0.5);
        float vignette = 1.0 - dot(screenCenter, screenCenter) * 0.5;
        mapped *= vignette;

        imageStore(outTex, px, vec4(mapped, 1.0));
        return;
    }

)" R"(
    // ── 2D TOP-DOWN VIEW (original) ──────────────────────────
    vec2 uv;
    uv.x = u_center.x + (float(px.x) / float(u_resolution.x) - 0.5) / u_zoom * aspect;
    uv.y = u_center.y + (float(px.y) / float(u_resolution.y) - 0.5) / u_zoom;

    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        imageStore(outTex, px, vec4(0.05, 0.05, 0.08, 1.0));
        return;
    }

    vec4 terrain = texture(u_terrain, uv);
    float elev = terrain.r;
    vec4 color;

    if (u_display_mode == 0) {
        // ── HIGH-FIDELITY ISLAND COMPOSITE VIEW ───────────────

        // Read all layer data
        vec4 oceanSfc = texture(u_ocean_sfc, uv);
        vec4 atmoSfc  = texture(u_atmo_sfc, uv);
        vec4 atmoMid  = texture(u_atmo_mid_layer, uv);
        vec4 soilData = texture(u_soil_layer, uv);
        vec4 floraData = texture(u_flora_layer, uv);
        vec4 faunaData = texture(u_fauna_layer, uv);
        vec4 reefData  = texture(u_reef_layer, uv);
        vec4 pelagicData = texture(u_pelagic_layer, uv);

        float sst = oceanSfc.a;
        float waveH = oceanSfc.b;
        float oceanSpeed = length(oceanSfc.rg);
        float humidity = atmoSfc.b;
        float cloudDensity = atmoMid.a;
        float soilMoisture = soilData.r;
        float floraDensity = floraData.r;
        float floraType = floraData.g;
        float floraHealth = floraData.a;
        float faunaPop = faunaData.r;
        float coralCover = reefData.r;
        float reefHealth = reefData.a;
        float pelagicDensity = pelagicData.r;

        // ── HILLSHADING ──────────────────────────────────────
        // Compute terrain normal from central differences
        float texelSize = 1.0 / float(u_grid_res);
        float hL = texture(u_terrain, uv - vec2(texelSize, 0)).r;
        float hR = texture(u_terrain, uv + vec2(texelSize, 0)).r;
        float hD = texture(u_terrain, uv - vec2(0, texelSize)).r;
        float hU = texture(u_terrain, uv + vec2(0, texelSize)).r;
        float dzdx = (hR - hL) / (2.0 * cellSize());
        float dzdy = (hU - hD) / (2.0 * cellSize());
        vec3 normal = normalize(vec3(-dzdx, -dzdy, 1.0));

        // Sun direction: from upper-left, elevated 45 degrees
        // Rotates slightly with time of day for subtle lighting changes
        float timeAngle = float(u_tick) * 0.004; // slow rotation
        vec3 sunDir = normalize(vec3(-0.5 + 0.2 * cos(timeAngle), -0.3 + 0.2 * sin(timeAngle), 0.8));
        float hillshade = max(dot(normal, sunDir), 0.0);
        // Ambient + diffuse
        float lighting = 0.35 + 0.65 * hillshade;

        // Micro-texture noise for surface detail
        float microNoise = licHash(uv * 300.0) * 0.06 + 0.97; // 0.97-1.03

        // ── OCEAN ────────────────────────────────────────────
        if (elev < 0.0) {
            float depth = -elev;

            // Water color from depth + temperature
            vec3 waterColor;
            if (depth > 600.0) {
                // Abyss
                float t = clamp((depth - 600.0) / 3400.0, 0.0, 1.0);
                waterColor = mix(vec3(0.01, 0.04, 0.12), vec3(0.005, 0.01, 0.04), t);
            } else if (depth > 100.0) {
                // Deep wall
                float t = clamp((depth - 100.0) / 500.0, 0.0, 1.0);
                waterColor = mix(vec3(0.04, 0.12, 0.32), vec3(0.01, 0.04, 0.12), t);
                // Wall face texture from hillshade
                waterColor *= 0.7 + 0.3 * hillshade;
            } else if (depth > 15.0) {
                // Mid-depth: blue with SST warmth
                float warmth = clamp((sst - 15.0) / 15.0, 0.0, 1.0);
                waterColor = mix(vec3(0.03, 0.08, 0.28), vec3(0.06, 0.2, 0.5), warmth);
            } else {
                // Shallow reef: transparent turquoise, seabed visible
                float transparency = clamp(1.0 - depth / 15.0, 0.0, 0.8);

                // Seabed color (sand + coral)
                vec3 seabedColor = vec3(0.6, 0.55, 0.4); // sandy
                if (coralCover > 0.05) {
                    vec3 coral = mix(vec3(0.5, 0.35, 0.2), vec3(0.85, 0.55, 0.25), reefHealth);
                    // Coral texture
                    float coralNoise = licHash(uv * 150.0);
                    coral *= 0.8 + 0.4 * coralNoise;
                    seabedColor = mix(seabedColor, coral, coralCover);
                }
                // Seabed darkened by depth
                seabedColor *= 0.5 + 0.5 * transparency;

                vec3 surfaceColor = vec3(0.1, 0.55, 0.65); // turquoise surface
                waterColor = mix(surfaceColor, seabedColor, transparency);
            }

            // Specular highlight on water surface (sun glint)
            if (depth < 200.0) {
                vec3 viewDir = vec3(0, 0, 1);
                vec3 waterNormal = normalize(vec3(
                    -oceanSfc.r * 0.02, -oceanSfc.g * 0.02, 1.0  // perturbed by current
                ));
                vec3 halfDir = normalize(sunDir + viewDir);
                float spec = pow(max(dot(waterNormal, halfDir), 0.0), 64.0);
                waterColor += vec3(1.0, 0.95, 0.8) * spec * 0.4;
            }

            // Wave foam
            float foam = clamp(abs(waveH) * 0.15, 0.0, 0.15);
            waterColor += foam;

            // LIC current streaks
            float pixelSize = 1.0 / (float(u_grid_res) * u_zoom);
            float lic = computeLIC(uv, oceanSfc.rg, pixelSize);
            float licStr = clamp(oceanSpeed * 3.0, 0.0, 0.5);
            waterColor *= mix(1.0, lic * 1.2 + 0.4, licStr);

            // Pelagic visitors
            if (pelagicDensity > 0.05) {
                waterColor = mix(waterColor, vec3(0.3, 0.7, 0.8), clamp(pelagicDensity * 0.2, 0.0, 0.1));
            }

            // ── Sediment plume from river discharge (2D) ──
            if (depth < 50.0) {
                float plumeStr2d = 0.0;
                float texSz2d = 1.0 / float(u_grid_res);
                // Check nearby cells for land with high sediment/flow
                for (int pdy2 = -2; pdy2 <= 2; pdy2++) {
                    for (int pdx2 = -2; pdx2 <= 2; pdx2++) {
                        vec2 nbrUV2 = uv + vec2(float(pdx2), float(pdy2)) * texSz2d;
                        if (nbrUV2.x < 0.0 || nbrUV2.x > 1.0 || nbrUV2.y < 0.0 || nbrUV2.y > 1.0) continue;
                        float nbrElev2 = texture(u_terrain, nbrUV2).r;
                        if (nbrElev2 >= 0.0) {
                            vec4 nbrSoil2 = texture(u_soil_layer, nbrUV2);
                            if (nbrSoil2.a > 0.25 && nbrSoil2.r > 0.3) {
                                float dist2 = length(vec2(float(pdx2), float(pdy2)));
                                plumeStr2d += nbrSoil2.a / (1.0 + dist2);
                            }
                        }
                    }
                }
                // Also local soil sediment (if any leaked into ocean cell)
                plumeStr2d += soilData.a * 2.0;

                if (plumeStr2d > 0.05) {
                    float depthFade2d = clamp(1.0 - depth / 50.0, 0.0, 1.0);
                    float plumeAlpha2d = clamp(plumeStr2d * depthFade2d * 0.4, 0.0, 0.55);
                    vec3 plumeCol2d = mix(vec3(0.45, 0.35, 0.18), vec3(0.6, 0.45, 0.2), licHash(uv * 60.0));
                    waterColor = mix(waterColor, plumeCol2d, plumeAlpha2d);
                }
            }

            color = vec4(waterColor, 1.0);

        // ── LAND ─────────────────────────────────────────────
        } else {
            vec3 landColor;

            if (elev < 5.0) {
                // Beach: sand with wet/dry variation
                vec3 drySand = vec3(0.88, 0.82, 0.62);
                vec3 wetSand = vec3(0.6, 0.55, 0.4);
                float wetness = clamp(soilMoisture * 3.0, 0.0, 1.0);
                landColor = mix(drySand, wetSand, wetness);
                // Sand texture
                landColor *= 0.95 + 0.1 * licHash(uv * 200.0);
            } else if (elev < 800.0) {
                // Lowland to mid-elevation
                float t = clamp((elev - 5.0) / 795.0, 0.0, 1.0);
                vec3 lowGreen = vec3(0.28, 0.52, 0.15);
                vec3 midGreen = vec3(0.18, 0.38, 0.1);
                vec3 highBrown = vec3(0.4, 0.32, 0.2);
                if (t < 0.7) {
                    landColor = mix(lowGreen, midGreen, t / 0.7);
                } else {
                    landColor = mix(midGreen, highBrown, (t - 0.7) / 0.3);
                }
            } else {
                // Highland to peak
                float t = clamp((elev - 800.0) / 700.0, 0.0, 1.0);
                vec3 rock = vec3(0.45, 0.4, 0.35);
                vec3 snow = vec3(0.92, 0.92, 0.95);
                landColor = mix(rock, snow, t * t); // quadratic = more rock, less snow
                // Rock texture
                landColor *= 0.9 + 0.2 * licHash(uv * 100.0);
            }

            // Flora overlay with texture variation
            if (floraDensity > 0.01) {
                vec3 vegColor;
                if (floraType < 0.5) vegColor = vec3(0.55, 0.72, 0.35);       // strand
                else if (floraType < 1.5) vegColor = vec3(0.15, 0.42, 0.22);  // mangrove (dark)
                else if (floraType < 2.5) vegColor = vec3(0.25, 0.55, 0.35);  // wetland
                else if (floraType < 3.5) vegColor = vec3(0.08, 0.38, 0.06);  // rainforest (deep green)
                else if (floraType < 4.5) vegColor = vec3(0.12, 0.45, 0.18);  // cloud forest
                else vegColor = vec3(0.48, 0.48, 0.25);                       // scrub

                // Canopy texture: taller = more variation
                float canopy = floraData.b;
                float canopyNoise = licHash(uv * 80.0 + canopy * 10.0);
                vegColor *= 0.8 + 0.4 * canopyNoise;

                // Health affects saturation
                float healthSat = mix(0.4, 1.0, clamp(floraHealth, 0.0, 1.0));
                vegColor = mix(vec3(dot(vegColor, vec3(0.3, 0.6, 0.1))), vegColor, healthSat);

                landColor = mix(landColor, vegColor, clamp(floraDensity * 1.8, 0.0, 0.85));
            }

            // ── River channels (2D top-down) ──
            float soilSed2d = soilData.a;
            if (soilSed2d > 0.25 && soilMoisture > 0.3) {
                float riverStr2d = clamp((soilSed2d - 0.25) * 3.0, 0.0, 1.0);
                vec3 riverCol2d = mix(vec3(0.12, 0.28, 0.45), vec3(0.06, 0.15, 0.32), riverStr2d);
                riverCol2d += vec3(0.015) * licHash(uv * 150.0 + float(u_tick) * 0.008);
                landColor = mix(landColor, riverCol2d, clamp(riverStr2d * 0.85, 0.0, 0.85));
            }

            // Soil moisture darkens subtly
            if (soilMoisture > 0.1) {
                landColor *= mix(1.0, 0.8, clamp(soilMoisture * 1.5, 0.0, 0.2));
            }

            // Fauna: very subtle warm spots
            if (faunaPop > 0.02) {
                landColor = mix(landColor, vec3(0.7, 0.5, 0.2), clamp(faunaPop * 2.0, 0.0, 0.08));
            }

            // Apply hillshading + micro-texture
            landColor *= lighting * microNoise;

            color = vec4(landColor, 1.0);
        }

        // ── ATMOSPHERIC OVERLAYS ─────────────────────────────

        // Rain: blue-grey haze over land
        if (humidity > 0.5 && elev > 0.0) {
            float rainStr = clamp((humidity - 0.5) * 3.0, 0.0, 0.25);
            vec3 rainColor = vec3(0.45, 0.48, 0.55);
            color.rgb = mix(color.rgb, rainColor, rainStr);
            // Rain streaks
            float streak = licHash(vec2(uv.x * 5.0, uv.y * 80.0 + float(u_tick) * 0.1));
            if (streak > 0.85) color.rgb += rainStr * 0.1;
        }

        // Clouds: soft, layered, with shadow
        if (cloudDensity > 0.03) {
            // Cloud shadow on terrain (before cloud itself)
            float shadowStr = clamp(cloudDensity * 0.6, 0.0, 0.35);
            color.rgb *= (1.0 - shadowStr);

            // Cloud layer: soft white with thickness variation
            float cloudNoise = licHash(uv * 20.0 + float(u_tick) * 0.001);
            float cloudThickness = cloudDensity * (0.7 + 0.6 * cloudNoise);
            vec3 cloudColor = mix(vec3(0.85, 0.85, 0.88), vec3(0.97, 0.97, 1.0), cloudNoise);
            // Sunlit edge
            cloudColor += vec3(0.1, 0.08, 0.05) * max(dot(vec3(0,0,1), sunDir), 0.0);
            color.rgb = mix(color.rgb, cloudColor, clamp(cloudThickness * 0.7, 0.0, 0.55));
        }

        // Atmospheric haze: distant areas slightly blue-ish
        float distFromIsland = length(uv - vec2(0.5));
        if (distFromIsland > 0.2) {
            float haze = clamp((distFromIsland - 0.2) * 1.5, 0.0, 0.15);
            color.rgb = mix(color.rgb, vec3(0.55, 0.6, 0.7), haze);
        }
)" R"(
    } else {
        vec4 layerData = texture(u_layer, uv);
        float value;

        // Auto-normalize: use actual data range from reduction pass
        float raw;
        if (u_channel == 0) {
            // Composite: use speed for velocity layers, R otherwise
            if (isVelocityLayer(u_display_mode)) {
                raw = length(layerData.rg);
            } else {
                raw = getScalarValue(u_display_mode, layerData);
                // For composite mode, still use auto range
            }
        } else if (u_channel == 1) { raw = layerData.r; }
        else if (u_channel == 2) { raw = layerData.g; }
        else if (u_channel == 3) { raw = layerData.b; }
        else { raw = layerData.a; }

        float rangeSize = u_norm_range.y - u_norm_range.x;
        if (rangeSize > 0.0001) {
            value = clamp((raw - u_norm_range.x) / rangeSize, 0.0, 1.0);
        } else {
            value = 0.5; // uniform data
        }

        color = texture(u_colormap, value);

        // Apply LIC for velocity layers in composite mode (channels 0)
        // Also apply for individual velocity channels (1=U, 2=V)
        bool useLIC = isVelocityLayer(u_display_mode) && (u_channel == 0 || u_channel == 1 || u_channel == 2);
        if (useLIC) {
            vec2 vel = layerData.rg;
            float speed = length(vel);
            float pixelSize = 1.0 / (float(u_grid_res) * u_zoom);

            float lic = computeLIC(uv, vel, pixelSize);

            float licStrength = clamp(speed * 2.0, 0.0, 0.8);
            float licMod = mix(1.0, lic * 1.5 + 0.25, licStrength);
            color.rgb *= licMod;

            float speedBright = clamp(speed * 0.5, 0.05, 1.0);
            color.rgb *= mix(0.3, 1.0, speedBright);
        }
    }

    // Coastline overlay
    if (u_show_coastline == 1) {
        float coast = terrain.a;
        if (coast < 0.02) {
            color = mix(color, vec4(1.0, 1.0, 1.0, 1.0), 0.5 * smoothstep(0.02, 0.0, coast));
        }
    }

    imageStore(outTex, px, color);
}
)";
}

// ── Soil layer shader ────────────────────────────────────────

std::string buildSoilShaderBody() {
    return R"(
uniform sampler2D u_soil_prev;      // previous soil state
uniform sampler2D u_atmo_surface;   // atmosphere surface (humidity = rain)
uniform sampler2D u_flora;          // flora layer (density, type, canopy, health)
uniform float u_dt;
uniform int u_tick;

uniform float u_precip_threshold;

const float RAIN_INPUT_RATE    = 0.05;    // much higher: moisture gain per unit humidity above threshold
const float EVAPOTRANSP_BASE   = 0.0001;  // reduced: let moisture accumulate
const float EVAPOTRANSP_FLORA  = 0.0003;  // reduced
const float DECOMPOSITION_RATE = 0.001;   // faster decomposition for faster nutrient cycling
const float FLORA_UPTAKE_RATE  = 0.0005;
const float LEACH_BASE         = 0.001;
const float EROSION_COEFF      = 0.001;   // increased for visible erosion
const float ROOT_FACTOR        = 3.0;     // flora root erosion resistance multiplier
const float SEDIMENT_TRANSPORT = 0.4;
const float ADVECT_SPEED       = 0.02;    // reduced from 0.5 — was draining moisture off island

// ── River / drainage network constants ──
const float FLOW_ACCUM_RATE    = 0.15;    // rate at which flow accumulates from uphill neighbors
const float RIVER_THRESHOLD    = 0.25;    // accumulated flow above this = river cell
const float RIVER_MOISTURE_BOOST = 0.02;  // moisture added to river cells per tick
const float RIVER_EROSION_MULT = 3.0;     // erosion multiplier in river channels
const float RIVER_SEDIMENT_RATE = 0.005;  // extra sediment picked up by river flow
const float COASTAL_SEDIMENT_BOOST = 2.0; // sediment amplification at coast for plume visibility

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);

    // Only active on land cells
    if (elev < 0.0) {
        imageStore(outTex, px, vec4(0.0));
        return;
    }

    float dx = cellSize();
    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Read previous soil state: moisture, nutrients, erosion_depth, sediment
    vec4 prev = texture(u_soil_prev, uv);
    float moisture  = prev.r;
    float nutrients = prev.g;
    float erosion   = prev.b;
    float sediment  = prev.a;

    // Initialize on first tick — start with moisture so flora can grow immediately
    if (u_tick == 0) {
        moisture  = 0.5;   // tropical island starts wet
        nutrients = 0.3;   // decent initial nutrients
        erosion   = 0.0;
        sediment  = 0.0;
    }

    // Read atmosphere surface: humidity (channel b) acts as rain proxy
    vec4 atmo = texture(u_atmo_surface, uv);
    float humidity = atmo.b;
    float windSpeed = length(atmo.rg);

    // Read flora (may be zero if not yet active)
    vec4 floraData = texture(u_flora, uv);
    float floraDensity = max(floraData.r, 0.0);

    // ── Moisture ──

    // Rain: tropical islands receive constant background precipitation
    // plus orographic enhancement and humidity-driven pulses
    float slopeVal = slope(px);
    float orographicBoost = 1.0 + slopeVal * windSpeed * 0.5;
    // Background tropical rain (always some, even in "dry" conditions)
    float bgRain = 0.005;
    // Humidity-driven rain (above adjusted threshold)
    float humidRain = RAIN_INPUT_RATE * max(humidity - u_precip_threshold + 0.3, 0.0) * orographicBoost;
    float rainAmount = bgRain + humidRain;
    moisture += rainAmount * u_dt;

    // Evapotranspiration
    float evapotransp = (EVAPOTRANSP_BASE + EVAPOTRANSP_FLORA * floraDensity) * u_dt;
    moisture -= evapotransp;

    // Downslope advection using upwind scheme on terrain gradient
    // Velocity field: v = -k * grad(elevation) (water flows downhill)
    float eL = elevation(px + ivec2(-1, 0));
    float eR = elevation(px + ivec2( 1, 0));
    float eD = elevation(px + ivec2( 0,-1));
    float eU = elevation(px + ivec2( 0, 1));

    float gradX = (eR - eL) / (2.0 * dx);
    float gradY = (eU - eD) / (2.0 * dx);

    // Flow velocity (negative gradient = downhill direction)
    // Clamp gradient to prevent extreme advection on steep terrain
    float clampedGradX = clamp(gradX, -0.1, 0.1);
    float clampedGradY = clamp(gradY, -0.1, 0.1);
    float flowU = -ADVECT_SPEED * clampedGradX;
    float flowV = -ADVECT_SPEED * clampedGradY;

    // Upwind advection: pick donor cell based on flow direction
    float moistL = texture(u_soil_prev, uv - vec2(texel.x, 0)).r;
    float moistR = texture(u_soil_prev, uv + vec2(texel.x, 0)).r;
    float moistD = texture(u_soil_prev, uv - vec2(0, texel.y)).r;
    float moistU = texture(u_soil_prev, uv + vec2(0, texel.y)).r;

    // Mask non-land neighbors: use current cell value if neighbor is ocean
    if (eL < 0.0) moistL = moisture;
    if (eR < 0.0) moistR = moisture;
    if (eD < 0.0) moistD = moisture;
    if (eU < 0.0) moistU = moisture;

    // Upwind flux in x: if flowU > 0, donor is left; if flowU < 0, donor is right
    float fluxX = (flowU > 0.0)
        ? flowU * (moistL - moisture) / dx
        : flowU * (moisture - moistR) / dx;

    // Upwind flux in y: if flowV > 0, donor is below; if flowV < 0, donor is above
    float fluxY = (flowV > 0.0)
        ? flowV * (moistD - moisture) / dx
        : flowV * (moisture - moistU) / dx;

    moisture += (fluxX + fluxY) * u_dt;
    moisture = clamp(moisture, 0.0, 1.0);

    // ── Flow accumulation (river drainage network) ──
    // Each cell receives flow from uphill neighbors proportional to slope.
    // Accumulated flow in the sediment channel (A) represents the drainage network.

    float flowSpeed = length(vec2(flowU, flowV));

    // Gather flow contributions from 8 neighbors (D8 flow accumulation)
    float flowAccum = sediment; // carry forward previous accumulation (with decay)
    flowAccum *= 0.95;          // slight decay so rivers don't grow unbounded

    // Add rainfall contribution as source term
    flowAccum += rainAmount * 0.5 * u_dt;

    // Receive flow from each neighbor if that neighbor is higher (flows toward us)
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx2 = -1; dx2 <= 1; dx2++) {
            if (dx2 == 0 && dy == 0) continue;
            ivec2 np = px + ivec2(dx2, dy);
            if (np.x < 0 || np.x >= u_grid_res || np.y < 0 || np.y >= u_grid_res) continue;
            float nElev = elevation(np);
            if (nElev < 0.0) continue; // skip ocean neighbors

            float elevDiff = nElev - elev;
            if (elevDiff > 0.0) {
                // Neighbor is higher -- it contributes flow to us
                float dist = (dx2 != 0 && dy != 0) ? 1.414 : 1.0;
                float slopeToUs = elevDiff / (dist * dx);
                vec2 nUV = (vec2(np) + 0.5) / float(u_grid_res);
                float neighborFlow = texture(u_soil_prev, nUV).a;
                flowAccum += FLOW_ACCUM_RATE * neighborFlow * clamp(slopeToUs, 0.0, 0.5) * u_dt;
            }
        }
    }

    // Determine if this cell is a river cell
    bool isRiver = flowAccum > RIVER_THRESHOLD;

    // River cells: boost moisture (water collects in channels)
    if (isRiver) {
        moisture += RIVER_MOISTURE_BOOST * u_dt;
        moisture = clamp(moisture, 0.0, 1.0);
    }

    // At coastal cells (low elevation near sea level), amplify sediment for plume
    float coastProximity = clamp(1.0 - elev / 8.0, 0.0, 1.0); // strongest at elev 0-8m
    if (isRiver && coastProximity > 0.0) {
        flowAccum += COASTAL_SEDIMENT_BOOST * flowAccum * coastProximity * u_dt;
    }

    // Write accumulated flow into sediment channel
    sediment = flowAccum;

    // ── Nutrients ──

    // Decomposition slowly adds nutrients
    float decomp = DECOMPOSITION_RATE * u_dt;
    nutrients += decomp;

    // Flora uptake removes nutrients
    nutrients -= FLORA_UPTAKE_RATE * floraDensity * u_dt;

    // Tropical model: leaching is HIGH when flora density is low
    // Without vegetation, nutrients crash quickly
    float leachRate = LEACH_BASE * (1.0 - floraDensity) * (1.0 - floraDensity);
    nutrients -= leachRate * nutrients * u_dt;

    // ── Erosion ──

    // Erosion proportional to slope * rainfall * inverse root resistance
    // River channels erode much faster (concentrated flow)
    float rootResistance = 1.0 / (1.0 + ROOT_FACTOR * floraDensity);
    float riverErosionMult = isRiver ? RIVER_EROSION_MULT : 1.0;
    float newErosion = EROSION_COEFF * slopeVal * rainAmount * rootResistance * riverErosionMult * u_dt;
    erosion += newErosion;

    // Rivers also carry additional sediment proportional to flow * slope
    if (isRiver) {
        sediment += RIVER_SEDIMENT_RATE * flowSpeed * slopeVal * u_dt;
    }

    // Clamp all channels
    moisture  = clamp(moisture,  0.0, 1.0);
    nutrients = clamp(nutrients, 0.0, 1.0);
    erosion   = clamp(erosion,   0.0, 10.0);
    sediment  = clamp(sediment,  0.0, 1.0);

    imageStore(outTex, px, vec4(moisture, nutrients, erosion, sediment));
}
)";
}

// ── Flora layer shader ───────────────────────────────────────

std::string buildFloraShaderBody() {
    return R"(
uniform sampler2D u_flora_prev;    // previous flora state
uniform sampler2D u_soil;          // soil layer (moisture, nutrients)
uniform sampler2D u_atmo_surface;  // atmosphere surface (wind, humidity)
uniform sampler2D u_fauna;         // fauna layer (population for seed dispersal)
uniform float u_dt;
uniform int u_tick;

// Vegetation type encoding
const float TYPE_STRAND       = 0.0;
const float TYPE_MANGROVE     = 1.0;
const float TYPE_WETLAND      = 2.0;
const float TYPE_RAINFOREST   = 3.0;
const float TYPE_CLOUD_FOREST = 4.0;
const float TYPE_SCRUB        = 5.0;

const float MAX_GROWTH_RATE  = 0.01;   // faster growth for visible results
const float DROUGHT_DAMAGE   = 0.001;  // health loss from low moisture
const float WIND_DAMAGE      = 0.001;
const float FLOOD_DAMAGE     = 0.001;
const float HEALTH_REGEN     = 0.005;  // faster health recovery
const float MORTALITY_THRESHOLD = 0.05;
const float SPREAD_RATE      = 0.005;  // seed dispersal rate

// Simple hash for sunlight noise (prefixed to avoid redefinition)
float floraHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);

    // Only active on land cells
    if (elev < 0.0) {
        imageStore(outTex, px, vec4(0.0));
        return;
    }

    // Read previous flora state: density, type, canopy_height, health
    vec4 prev = texture(u_flora_prev, uv);
    float density      = prev.r;
    float vegType      = prev.g;
    float canopyHeight = prev.b;
    float health       = prev.a;

    // Initialize on first tick — pre-seed with tropical vegetation
    if (u_tick == 0) {
        density      = 0.3 + 0.3 * floraHash(uv * 20.0); // start with varied vegetation
        health       = 0.9;
        canopyHeight = 0.3;
        // Initial type from elevation
        if (elev < 10.0) vegType = TYPE_STRAND;
        else if (elev < 100.0) vegType = TYPE_RAINFOREST;
        else if (elev < 800.0) vegType = TYPE_RAINFOREST;
        else vegType = TYPE_CLOUD_FOREST;
    }

    // Read soil: moisture (r), nutrients (g)
    vec4 soilData = texture(u_soil, uv);
    float soilMoisture  = max(soilData.r, 0.1); // ensure minimum moisture for tropical island
    float soilNutrients = max(soilData.g, 0.05); // minimum nutrients

    // Read atmosphere: wind (rg), humidity (b)
    vec4 atmo = texture(u_atmo_surface, uv);
    float windSpeed = length(atmo.rg);
    float humidity  = atmo.b;

    // ── Sunlight approximation ──
    // Elevation bonus: higher = more sun (above cloud layer)
    // South-facing slope bonus (tropics): approximate from terrain gradient
    float slopeVal = slope(px);

    // Terrain gradient for aspect (south = +y in our convention)
    vec2 texel = vec2(1.0 / float(u_grid_res));
    float eD = elevation(px + ivec2(0, -1));
    float eU = elevation(px + ivec2(0,  1));
    float gradY = (eU - eD) / (2.0 * cellSize());
    // Positive gradY = slope faces south (more sun in tropics)
    float aspectSun = clamp(0.7 + 0.3 * gradY * 5.0, 0.3, 1.0);

    float elevSun = clamp(1.0 - elev / 2000.0 * 0.3, 0.5, 1.0); // slight reduction at very high elev
    float sunlight = aspectSun * elevSun;

    // Small noise variation for spatial heterogeneity
    sunlight *= 0.9 + 0.2 * floraHash(uv * 50.0);

    // ── Growth rate ──
    // Use saturating functions so growth isn't killed by low values of any single factor
    float moistureFactor = soilMoisture / (soilMoisture + 0.1);  // half-max at 0.1
    float nutrientFactor = soilNutrients / (soilNutrients + 0.05); // half-max at 0.05
    float growthRate = MAX_GROWTH_RATE * moistureFactor * nutrientFactor * sunlight;

    // ── Determine vegetation type by strongest growth condition ──
    float scores[6];

    // Strand: coastal < 10m elevation, salt-tolerant
    float coastDist = distToCoast(px);
    scores[0] = (elev < 10.0 && coastDist < 0.05) ? 0.6 + 0.4 * (1.0 - elev / 10.0) : 0.0;

    // Mangrove: coastal, wet, brackish interface
    scores[1] = (elev < 5.0 && coastDist < 0.03 && soilMoisture > 0.6) ? 0.8 : 0.0;

    // Wetland: low inland, high moisture
    scores[2] = (elev < 100.0 && elev >= 0.0 && soilMoisture > 0.7) ? 0.5 + 0.5 * soilMoisture : 0.0;

    // Rainforest: mid-elevation, wet
    scores[3] = (elev >= 10.0 && elev < 800.0 && soilMoisture > 0.4 && soilNutrients > 0.2)
        ? 0.5 + 0.3 * soilMoisture + 0.2 * soilNutrients : 0.0;

    // Cloud forest: above ~800m
    scores[4] = (elev >= 800.0 && soilMoisture > 0.3)
        ? 0.5 + 0.3 * min(humidity, 1.0) + 0.2 * (1.0 - clamp((elev - 800.0) / 1200.0, 0.0, 1.0)) : 0.0;

    // Scrub: high/dry/low nutrients (fallback)
    scores[5] = 0.3 + 0.3 * (1.0 - soilMoisture) + 0.2 * (1.0 - soilNutrients);

    // Find type with highest score
    float bestScore = scores[0];
    float bestType = 0.0;
    for (int i = 1; i < 6; i++) {
        if (scores[i] > bestScore) {
            bestScore = scores[i];
            bestType = float(i);
        }
    }

    // Smoothly transition type (avoid abrupt flipping)
    // Preserve succession stage (fractional part) while transitioning base type
    float prevStage = fract(vegType) * 3.0; // 0=pioneer, 1=intermediate, 2=climax
    vegType = mix(floor(vegType), bestType, 0.05);
    float baseType = floor(vegType + 0.5);

    // ── Succession Stages ──
    // Encode in type channel fractional part: floor(type) = veg type, fract(type)*3 = stage
    float successionStage = prevStage;

    // After fire: reset to pioneer
    if (health < 0.15) {
        successionStage = 0.0;
    }

    // Pioneer -> intermediate: canopy > 0.2 (proxy for density > 0.3 sustained ~500 ticks)
    if (successionStage < 0.5 && canopyHeight > 0.2 && density > 0.3) {
        successionStage = 1.0;
    }

    // Intermediate -> climax: canopy > 0.6 and health > 0.7
    if (successionStage > 0.5 && successionStage < 1.5 && canopyHeight > 0.6 && health > 0.7) {
        successionStage = 2.0;
    }

    // Encode succession stage back into vegType fractional part
    vegType = baseType + clamp(successionStage, 0.0, 2.0) / 3.0;

    // Growth rate modifier by succession stage
    float successionGrowthMod = 1.0;
    if (successionStage < 0.5)       successionGrowthMod = 1.5; // pioneer: fast growth
    else if (successionStage < 1.5)  successionGrowthMod = 1.0; // intermediate
    else                             successionGrowthMod = 0.7; // climax: slow but tall

    // ── Seasonal Phenology ──
    float season = sin(float(u_tick) * 2.0 * 3.14159 / 10000.0); // one year per 10000 ticks
    // Growing season (season > 0): boost growth
    // Dry season (season < 0): reduce growth, increase drought stress
    float seasonalMod = 1.0;
    if (season > 0.0) {
        seasonalMod = 1.0 + 0.3 * season;
    } else {
        seasonalMod = 1.0 + 0.1 * season; // reduces growth in dry season
    }

    // Fruiting season: when season transitions from positive to negative
    // Encoded as slight density boost (food availability for fauna)
    bool fruitingSeason = (season > -0.1 && season < 0.1 && density > 0.3);

    // Apply succession and seasonal modifiers to growth rate
    growthRate *= successionGrowthMod * seasonalMod;

    // ── Logistic growth ──
    growthRate *= (1.0 - density);  // logistic cap
    density += growthRate * u_dt;

    // Competition: density capped at 1.0
    density = min(density, 1.0);

    // ── Vegetation spread / seed dispersal ──
    // Read flora density from 4 cardinal neighbors (reuse texel from above)
    float nL = texture(u_flora_prev, uv - vec2(texel.x, 0.0)).r;
    float nR = texture(u_flora_prev, uv + vec2(texel.x, 0.0)).r;
    float nD = texture(u_flora_prev, uv - vec2(0.0, texel.y)).r;
    float nU = texture(u_flora_prev, uv + vec2(0.0, texel.y)).r;

    // Mask non-land neighbors (no spread from ocean)
    float eLn = elevation(px + ivec2(-1, 0));
    float eRn = elevation(px + ivec2( 1, 0));
    float eDn = elevation(px + ivec2( 0,-1));
    float eUn = elevation(px + ivec2( 0, 1));
    if (eLn < 0.0) nL = 0.0;
    if (eRn < 0.0) nR = 0.0;
    if (eDn < 0.0) nD = 0.0;
    if (eUn < 0.0) nU = 0.0;

    // Read fauna population for animal-mediated dispersal
    float faunaPop = texture(u_fauna, uv).r;

    // Wind + animal dispersal factor
    float dispersalFactor = (windSpeed * 0.1 + faunaPop) * SPREAD_RATE;

    // Seeds spread from higher-density neighbors into this cell
    float spreadIn = 0.0;
    spreadIn += max(0.0, nL - density);
    spreadIn += max(0.0, nR - density);
    spreadIn += max(0.0, nD - density);
    spreadIn += max(0.0, nU - density);
    density += spreadIn * dispersalFactor * u_dt;

    density = min(density, 1.0);

    // ── Canopy Light Competition ──
    // Read neighbor canopy heights
    float nCanopyL = texture(u_flora_prev, uv - vec2(texel.x, 0.0)).b;
    float nCanopyR = texture(u_flora_prev, uv + vec2(texel.x, 0.0)).b;
    float nCanopyD = texture(u_flora_prev, uv - vec2(0.0, texel.y)).b;
    float nCanopyU = texture(u_flora_prev, uv + vec2(0.0, texel.y)).b;

    // Mask ocean neighbors
    if (eLn < 0.0) nCanopyL = 0.0;
    if (eRn < 0.0) nCanopyR = 0.0;
    if (eDn < 0.0) nCanopyD = 0.0;
    if (eUn < 0.0) nCanopyU = 0.0;

    float avgNeighborCanopy = (nCanopyL + nCanopyR + nCanopyD + nCanopyU) / 4.0;
    bool isTallest = (canopyHeight >= nCanopyL && canopyHeight >= nCanopyR
                   && canopyHeight >= nCanopyD && canopyHeight >= nCanopyU);

    // If neighbors overshadow this cell by 0.2+, reduce growth (shade penalty)
    float lightCompetitionMod = 1.0;
    if (avgNeighborCanopy > canopyHeight + 0.2) {
        lightCompetitionMod = 0.5; // shaded: 50% growth reduction
    }
    // If this cell is tallest, sunlight bonus
    if (isTallest && canopyHeight > 0.05) {
        lightCompetitionMod = 1.2; // +20% growth
    }
    // Apply light competition retroactively to density growth this tick
    float growthThisTick = growthRate * u_dt;
    float lightAdjust = growthThisTick * (lightCompetitionMod - 1.0);
    density += lightAdjust;
    density = clamp(density, 0.0, 1.0);

    // ── Mycorrhizal Networks ──
    // Count dense neighbors (density > 0.3)
    int denseNeighborCount = 0;
    if (nL > 0.3) denseNeighborCount += 1;
    if (nR > 0.3) denseNeighborCount += 1;
    if (nD > 0.3) denseNeighborCount += 1;
    if (nU > 0.3) denseNeighborCount += 1;

    // Forest network: self density > 0.4 and at least 2 dense neighbors
    bool inForestNetwork = (density > 0.4 && denseNeighborCount >= 2);
    if (inForestNetwork) {
        // Nutrient sharing bonus
        health += 0.002 * u_dt;
    } else if (denseNeighborCount == 0) {
        // Isolated tree penalty: 20% slower growth (applied to density)
        density -= growthRate * u_dt * 0.2;
        density = max(density, 0.0);
    }

    // ── Canopy height ──
    // Canopy grows with density, type determines max height
    float maxCanopy = 1.0;
    // Use baseType (floor of vegType) since fractional part now encodes succession
    float roundedType = baseType;
    if (roundedType == TYPE_STRAND)            maxCanopy = 0.2;
    else if (roundedType == TYPE_MANGROVE)     maxCanopy = 0.4;
    else if (roundedType == TYPE_WETLAND)      maxCanopy = 0.3;
    else if (roundedType == TYPE_RAINFOREST)   maxCanopy = 1.0;
    else if (roundedType == TYPE_CLOUD_FOREST) maxCanopy = 0.8;
    else if (roundedType == TYPE_SCRUB)        maxCanopy = 0.15;

    // Succession stage limits canopy max: pioneer 0.3, intermediate 0.6, climax 1.0
    float successionCanopyLimit = 1.0;
    if (successionStage < 0.5)       successionCanopyLimit = 0.3;
    else if (successionStage < 1.5)  successionCanopyLimit = 0.6;
    else                             successionCanopyLimit = 1.0;
    maxCanopy *= successionCanopyLimit;

    float targetCanopy = density * maxCanopy;
    canopyHeight = mix(canopyHeight, targetCanopy, 0.02);

    // ── Health ──
    // Regeneration
    health += HEALTH_REGEN * u_dt;

    // Drought damage: low soil moisture
    if (soilMoisture < 0.2) {
        health -= DROUGHT_DAMAGE * (0.2 - soilMoisture) / 0.2 * u_dt;
    }

    // Increased drought stress during dry season
    if (season < 0.0 && soilMoisture < 0.3) {
        health -= DROUGHT_DAMAGE * abs(season) * 0.5 * u_dt;
    }

    // ── Storm damage: wind exceeding threshold ──
    if (windSpeed > 12.0) {
        float stormDamage = max(0.0, windSpeed - 12.0) * 0.01 * u_dt;
        // Tall canopy (>0.5) is more vulnerable to wind
        float canopyVulnerability = 1.0 + max(0.0, canopyHeight - 0.5) * 2.0;
        health -= stormDamage * canopyVulnerability;
        // Trees blown down: if health critically low from storm, reduce canopy
        if (health < 0.2) {
            canopyHeight *= (1.0 - 0.05 * u_dt);
        }
    } else if (windSpeed > 10.0) {
        // Moderate wind damage (original behavior for 10-12 m/s range)
        health -= WIND_DAMAGE * (windSpeed - 10.0) / 10.0 * u_dt;
    }

    // Flooding damage: excessive moisture
    if (soilMoisture > 0.95) {
        health -= FLOOD_DAMAGE * u_dt;
    }

    health = clamp(health, 0.0, 1.0);

    // ── Wildfire ──
)" R"(
    // Fire conditions: low soil moisture (drought) + high wind + sufficient fuel
    if (density > 0.3) {
        float fireProb = 0.0001 * max(0.0, 1.0 - soilMoisture * 3.0) * windSpeed * density;

        // Vegetation type fire susceptibility: scrub most prone, rainforest least
        float fireTypeMultiplier = 1.0;
        if (roundedType == TYPE_SCRUB)          fireTypeMultiplier = 2.0;
        else if (roundedType == TYPE_STRAND)    fireTypeMultiplier = 1.5;
        else if (roundedType == TYPE_WETLAND)   fireTypeMultiplier = 0.5;
        else if (roundedType == TYPE_MANGROVE)  fireTypeMultiplier = 0.3;
        else if (roundedType == TYPE_CLOUD_FOREST) fireTypeMultiplier = 0.6;
        else if (roundedType == TYPE_RAINFOREST)   fireTypeMultiplier = 0.4;
        fireProb *= fireTypeMultiplier;

        // Fire spreads from neighbors: if a neighbor recently burned (health < 0.1)
        float nHealthL = texture(u_flora_prev, uv - vec2(texel.x, 0.0)).a;
        float nHealthR = texture(u_flora_prev, uv + vec2(texel.x, 0.0)).a;
        float nHealthD = texture(u_flora_prev, uv - vec2(0.0, texel.y)).a;
        float nHealthU = texture(u_flora_prev, uv + vec2(0.0, texel.y)).a;

        bool neighborBurned = (nHealthL < 0.1 && eLn >= 0.0)
                           || (nHealthR < 0.1 && eRn >= 0.0)
                           || (nHealthD < 0.1 && eDn >= 0.0)
                           || (nHealthU < 0.1 && eUn >= 0.0);
        if (neighborBurned && soilMoisture < 0.4) {
            fireProb *= 100.0;
        }

        // Use noise as random trigger
        float fireRoll = floraHash(uv * 1000.0 + float(u_tick) * 0.01);
        if (fireRoll < fireProb) {
            density      = 0.05;
            health       = 0.1;
            canopyHeight = 0.0;
        }
    }

    // ── Invasive Species ──
    // Invasive = type 5.5 (scrub base + fractional encodes invasive pioneer)
    bool isInvasive = (abs(vegType - 5.5) < 0.1);

    // After fire or storm damage: chance of invasive colonization
    if (health < 0.2 && density < 0.1 && !isInvasive) {
        float invasiveRoll = floraHash(uv * 777.0 + float(u_tick) * 0.03);
        if (invasiveRoll < 0.2) {
            vegType = 5.5; // invasive: scrub base + invasion marker
            isInvasive = true;
            successionStage = 0.0;
        }
    }

    if (isInvasive) {
        // Invasive grows 3x faster, spreads 2x faster
        density += growthRate * u_dt * 2.0; // extra 2x on top of normal (~3x total)
        // Lower canopy max for invasive
        canopyHeight = min(canopyHeight, 0.4);
        // Reduces soil nutrients faster (encoded as health drain)
        health -= 0.001 * u_dt;
        // Outcompeted by healthy native forest
        float nDensityL = texture(u_flora_prev, uv - vec2(texel.x, 0.0)).r;
        float nTypeL    = texture(u_flora_prev, uv - vec2(texel.x, 0.0)).g;
        float nDensityR = texture(u_flora_prev, uv + vec2(texel.x, 0.0)).r;
        float nTypeR    = texture(u_flora_prev, uv + vec2(texel.x, 0.0)).g;
        float nDensityD = texture(u_flora_prev, uv - vec2(0.0, texel.y)).r;
        float nTypeD    = texture(u_flora_prev, uv - vec2(0.0, texel.y)).g;
        float nDensityU = texture(u_flora_prev, uv + vec2(0.0, texel.y)).r;
        float nTypeU    = texture(u_flora_prev, uv + vec2(0.0, texel.y)).g;
        float nativeCompetition = 0.0;
        if (nDensityL > 0.5 && abs(nTypeL - 5.5) > 0.1) nativeCompetition += 1.0;
        if (nDensityR > 0.5 && abs(nTypeR - 5.5) > 0.1) nativeCompetition += 1.0;
        if (nDensityD > 0.5 && abs(nTypeD - 5.5) > 0.1) nativeCompetition += 1.0;
        if (nDensityU > 0.5 && abs(nTypeU - 5.5) > 0.1) nativeCompetition += 1.0;
        if (nativeCompetition >= 2.0) {
            density -= 0.003 * u_dt;
            if (density < 0.15) {
                vegType = TYPE_SCRUB; // revert to native scrub
                isInvasive = false;
            }
        }
    }

    // Mortality: if health very low, density declines
    if (health < MORTALITY_THRESHOLD) {
        density -= 0.005 * (MORTALITY_THRESHOLD - health) / MORTALITY_THRESHOLD * u_dt;
    }

    // ── Seed Banks ──
    // When vegetation is destroyed, save type as dormant seeds
    if (density < 0.05 && density > 0.001) {
        density = 0.01; // dormant seed bank persists
        // Type channel preserved -- seeds remember what grew here
    }
    // Seed bank activation: soil moisture recovers above 0.3
    if (density > 0.005 && density <= 0.01 && soilMoisture > 0.3) {
        density += growthRate * u_dt * 2.0; // accelerated germination
    }
    // Accelerated growth from seed bank while density < 0.2
    if (density > 0.01 && density < 0.2 && soilMoisture > 0.3) {
        density += growthRate * u_dt * 1.0; // extra growth from stored seeds
    }

    // ── Fruiting season: slight density boost for fauna food availability ──
    if (fruitingSeason) {
        density += 0.001 * u_dt;
    }

    density = clamp(density, 0.0, 1.0);
    canopyHeight = clamp(canopyHeight, 0.0, 1.0);

    imageStore(outTex, px, vec4(density, vegType, canopyHeight, health));
}
)";
}

// ── Fauna layer shader ───────────────────────────────────────

std::string buildFaunaShaderBody() {
    return R"(
uniform sampler2D u_fauna_prev;    // previous fauna state
uniform sampler2D u_flora;         // flora layer (density)
uniform sampler2D u_soil;          // soil layer (moisture)
uniform sampler2D u_atmo_surface;  // atmosphere surface (wind, humidity)
uniform float u_dt;
uniform int u_tick;

const float HERB_GROWTH_RATE   = 0.002;   // herbivore reproduction rate
const float PRED_GROWTH_RATE   = 0.001;   // predator reproduction rate
const float HERB_DEATH_RATE    = 0.001;   // herbivore natural death rate
const float PRED_DEATH_RATE    = 0.002;   // predator starvation rate
const float PREDATION_A        = 0.005;   // predation efficiency
const float PREDATION_B        = 0.5;     // predator handling time coefficient
const float MIGRATION_STRENGTH = 0.3;     // migration bias strength
const float STRESS_RECOVERY    = 0.0005;  // stress recovery per tick

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);

    // Only active on land cells
    if (elev < 0.0) {
        imageStore(outTex, px, vec4(0.0));
        return;
    }

    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Read previous fauna state: population, species_mix, migration_direction, stress
    vec4 prev = texture(u_fauna_prev, uv);
    float population = prev.r;
    float speciesMix = prev.g;  // 0=herbivore, 0.5=balanced, 1=predator
    float migDir     = prev.b;  // encoded as angle / (2*PI)
    float stress     = prev.a;

    // Initialize on first tick
    if (u_tick == 0) {
        population = 0.05;
        speciesMix = 0.3; // herbivore-dominated start
        migDir     = 0.0;
        stress     = 0.0;
    }

    // Read flora state (density in r, health in a)
    vec4 floraData = texture(u_flora, uv);
    float floraDensity = max(floraData.r, 0.0);
    float floraHealth  = floraData.a;

    // Read soil moisture (channel r)
    vec4 soilData = texture(u_soil, uv);
    float soilMoisture = soilData.r;

    // Read atmosphere: wind speed from atmo_surface
    vec4 atmoData = texture(u_atmo_surface, uv);
    float windSpeed = length(atmoData.rg);

    // ── Decompose population into herbivore and predator fractions ──
    float herbFrac = 1.0 - speciesMix;
    float predFrac = speciesMix;
    float herbPop = population * herbFrac;
    float predPop = population * predFrac;

    // ── Herbivore carrying capacity proportional to flora density ──
    float herbCapacity = floraDensity;

    // ── Predator-prey: ratio-dependent functional response ──
    // predation = a * prey / (prey + b * predator)
    float predation = 0.0;
    if (herbPop + PREDATION_B * predPop > 0.001) {
        predation = PREDATION_A * herbPop / (herbPop + PREDATION_B * predPop);
    }

    // Herbivore dynamics: logistic growth - predation
    float herbGrowth = HERB_GROWTH_RATE * herbPop * (1.0 - herbPop / max(herbCapacity, 0.01));
    float herbLoss   = predation * predPop;
    herbPop += (herbGrowth - herbLoss - HERB_DEATH_RATE * herbPop) * u_dt;

    // Predator dynamics: gains from predation - starvation
    float predGrowth = PRED_GROWTH_RATE * predation * predPop;
    predPop += (predGrowth - PRED_DEATH_RATE * predPop) * u_dt;

    // Clamp
    herbPop = clamp(herbPop, 0.0, 1.0);
    predPop = clamp(predPop, 0.0, 1.0);

    // Recombine
    population = herbPop + predPop;
    population = clamp(population, 0.0, 1.0);
    speciesMix = (population > 0.001) ? predPop / population : 0.3;

    // ── Migration: bias toward higher flora density (food gradient) ──
    float fL = texture(u_flora, uv - vec2(texel.x, 0)).r;
    float fR = texture(u_flora, uv + vec2(texel.x, 0)).r;
    float fD = texture(u_flora, uv - vec2(0, texel.y)).r;
    float fU = texture(u_flora, uv + vec2(0, texel.y)).r;

    // Mask non-land neighbors
    float eL = elevation(px + ivec2(-1, 0));
    float eR = elevation(px + ivec2( 1, 0));
    float eD = elevation(px + ivec2( 0,-1));
    float eU = elevation(px + ivec2( 0, 1));
    if (eL < 0.0) fL = 0.0;
    if (eR < 0.0) fR = 0.0;
    if (eD < 0.0) fD = 0.0;
    if (eU < 0.0) fU = 0.0;

    float foodGradX = fR - fL;
    float foodGradY = fU - fD;
    float gradLen = length(vec2(foodGradX, foodGradY));

    if (gradLen > 0.001) {
        // Migration direction as normalized angle / (2*PI)
        float angle = atan(foodGradY, foodGradX);
        migDir = mix(migDir, angle / 6.2831853 + 0.5, MIGRATION_STRENGTH);
    }

    // Apply small migration effect: population moves toward higher food
    if (gradLen > 0.001) {
        // Donor-cell advection along food gradient
        vec2 migVec = normalize(vec2(foodGradX, foodGradY)) * MIGRATION_STRENGTH;
        float donorPop = (migVec.x > 0.0)
            ? texture(u_fauna_prev, uv - vec2(texel.x, 0)).r
            : texture(u_fauna_prev, uv + vec2(texel.x, 0)).r;
        float donorPopY = (migVec.y > 0.0)
            ? texture(u_fauna_prev, uv - vec2(0, texel.y)).r
            : texture(u_fauna_prev, uv + vec2(0, texel.y)).r;

        float migFlux = 0.01 * (donorPop + donorPopY - 2.0 * population) * u_dt;
        population += migFlux;
    }

    population = clamp(population, 0.0, 1.0);

    // ── Stress ──
    // Low flora -> habitat stress
    float habitatStress = max(0.3 - floraDensity, 0.0) / 0.3;
    // Overpopulation stress
    float overPopStress = max(population - 0.8, 0.0) / 0.2;
    // Extreme conditions: very dry
    float envStress = max(0.15 - soilMoisture, 0.0) / 0.15;

    float stressInput = (habitatStress + overPopStress + envStress) * 0.002;
    stress += stressInput * u_dt;

    // Storm stress: high wind increases fauna stress
    stress += max(0.0, windSpeed - 10.0) * 0.005 * u_dt;

    // Damaged habitat stress: low flora health (e.g. post-fire, post-storm) increases stress
    if (floraHealth < 0.3) {
        stress += (0.3 - floraHealth) * 0.003 * u_dt;
    }

    // Recovery
    stress -= STRESS_RECOVERY * u_dt;
    stress = clamp(stress, 0.0, 1.0);

    imageStore(outTex, px, vec4(population, speciesMix, migDir, stress));
}
)";
}

// ── Reef / Benthic ecosystem shader ──────────────────────────

std::string buildReefShaderBody() {
    return R"(
uniform sampler2D u_reef_prev;       // previous reef state
uniform sampler2D u_ocean_surface;   // SST (channel a), wave_height (channel b)
uniform sampler2D u_ocean_mid;       // mid-depth temperature (channel b)
uniform float u_dt;
uniform int u_tick;

const float CORAL_GROWTH_MAX   = 0.003;   // max coral growth per tick
const float BLEACH_STRESS_RATE = 0.005;    // stress accumulation rate when SST > 29
const float BLEACH_RECOVERY    = 0.002;    // stress recovery rate when SST <= 29
const float RECOVERY_RATE      = 0.005;    // post-bleaching coral regrowth
const float ALGAE_GROWTH_RATE  = 0.004;    // algae growth when coral is low
const float ALGAE_GRAZING      = 0.006;    // algae grazed by invertebrates
const float INVERT_GROWTH_RATE = 0.003;    // invertebrate growth from coral health
const float INVERT_DECAY_RATE  = 0.002;    // invertebrate natural decline
const float LIGHT_ATTENUATION  = 0.06;     // k for exp(-k*depth)
const float SEDIMENT_PENALTY   = 0.5;      // coral suppression from coastal turbidity
const float RECRUIT_RATE       = 0.003;    // larval recruitment rate from neighbors
const float COTS_CORAL_LOSS    = 0.01;     // coral eaten by COTS per tick
const float COTS_DECAY         = 0.995;    // COTS decline per tick without food
const float SEAGRASS_GROWTH    = 0.003;    // seagrass growth rate on sandy substrate

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);

    // Only active in shallow ocean cells: depth 0-30m (elevation -30 to 0)
    float depth = -elev;
    if (elev >= 0.0 || depth > 30.0) {
        imageStore(outTex, px, vec4(0.0));
        return;
    }

    // Read previous reef state: coral_cover, algae_cover, invertebrate_density, reef_health
    vec4 prev = texture(u_reef_prev, uv);
    float coral   = prev.r;
    float algae   = prev.g;
    float inverts = prev.b;
    float rHealth = prev.a;

    // Initialize on first tick
    if (u_tick == 0) {
        coral   = 0.3;
        algae   = 0.1;
        inverts = 0.2;
        rHealth = 0.5;
    }

    // Read ocean surface: velocity.xy, wave_height (b), SST (a)
    vec4 oceanSurf = texture(u_ocean_surface, uv);
    float sst        = oceanSurf.a;
    float waveHeight = abs(oceanSurf.b);

    // Read ocean mid: temperature (channel b)
    vec4 oceanMid = texture(u_ocean_mid, uv);
    float midTemp = oceanMid.b;

    // ── Light attenuation with depth ──
    float lightFactor = exp(-LIGHT_ATTENUATION * depth);

    // ── Sedimentation penalty near coast ──
    float coastDist = distToCoast(px);
    float localSlope = slope(px);
    float sedPenalty = 1.0;
    if (coastDist < 0.1) {
        sedPenalty = 1.0 - SEDIMENT_PENALTY * (1.0 - coastDist / 0.1);
    }

    // ── Feature 6: Ocean Acidification ──
    // Slow background reduction in calcification over very long timescales
    float tickF = float(u_tick);
    float acidification = tickF * 0.0000001;
    float acidFactor = max(0.3, 1.0 - acidification);

    // ── Feature 1: Coral Morphology Diversity ──
    // Wave height determines morphology bias:
    //   Low waves  -> branching dominates (fast growth, fragile)
    //   High waves -> massive dominates   (slow growth, storm-resistant)
    // morphBias: 0.0 = pure branching, 1.0 = pure massive
    // Stored in the invertebrate channel's fractional encoding:
    //   inverts stores population in [0..0.99], morphBias encoded in third decimal
    float prevMorphBias = fract(prev.b * 100.0);  // extract encoded morphology from inverts
    // Compute target morphology from wave environment
    float targetMorph = smoothstep(0.3, 1.5, waveHeight);
    // Smooth transition of morphology bias
    float morphBias = mix(prevMorphBias, targetMorph, 0.02);
    morphBias = clamp(morphBias, 0.0, 1.0);

    // Morphology affects growth rate and storm vulnerability
    // branching (morphBias~0): growthMult=2.0, damageMult=1.0
    // massive   (morphBias~1): growthMult=0.5, damageMult=0.3
    float morphGrowthMult = mix(2.0, 0.5, morphBias);
    float morphDamageMult = mix(1.0, 0.3, morphBias);

    // ── Coral growth ──
    // Temperature-dependent growth: peaks at 25-29C, zero below 18C
    float tempGrowth = 0.0;
    if (sst >= 18.0 && sst <= 29.0) {
        // Ramp up from 18 to 25, plateau 25-29
        if (sst < 25.0) {
            tempGrowth = (sst - 18.0) / 7.0;
        } else {
            tempGrowth = 1.0;
        }
    }

    // Apply morphology growth multiplier and acidification factor
    float coralGrowth = CORAL_GROWTH_MAX * tempGrowth * lightFactor * sedPenalty
                      * morphGrowthMult * acidFactor;

    // ── Cumulative bleaching model ──
    // Track thermal stress via reef_health reduction rate
    // When SST > 29C, stress accumulates and damages coral
    // When SST <= 29C, stress slowly recovers
    float thermalStress = 0.0;
    if (sst > 29.0) {
        // Degree-heating-weeks analog: stress proportional to excess temperature
        float excess = sst - 29.0;
        thermalStress = BLEACH_STRESS_RATE * excess;
        // Bleaching: coral cover declines proportional to accumulated stress
        // Use reef_health as a stress memory — low health means ongoing stress
        float bleachSeverity = thermalStress * (1.0 + 2.0 * (1.0 - rHealth));
        coral -= bleachSeverity * u_dt;
        // Also zero growth during bleaching
        coralGrowth = 0.0;
    } else {
        // Recovery: reef health gradually returns when stress absent
        rHealth += BLEACH_RECOVERY * u_dt;
    }

    // ── Storm damage modulated by morphology ──
    // High wave events damage coral; branching is more fragile, massive is resistant
    if (waveHeight > 1.5) {
        float stormDamage = (waveHeight - 1.5) * 0.005 * morphDamageMult;
        coral -= stormDamage * u_dt;
    }

    // Apply coral growth (suppressed post-bleaching if health is still low)
    float recoverySuppress = clamp(rHealth * 2.0, 0.0, 1.0);
    // Post-bleaching regrowth at slower rate
    float effectiveGrowth = (rHealth < 0.5)
        ? RECOVERY_RATE * recoverySuppress
        : coralGrowth;
    coral += effectiveGrowth * u_dt;

    // ── Feature 2 & 3: Spatial Recruitment (Larval Dispersal) & Mass Spawning ──
    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Read 4 cardinal neighbors
    vec4 nL = texture(u_reef_prev, uv + vec2(-texel.x, 0.0));
    vec4 nR = texture(u_reef_prev, uv + vec2( texel.x, 0.0));
    vec4 nD = texture(u_reef_prev, uv + vec2(0.0, -texel.y));
    vec4 nU = texture(u_reef_prev, uv + vec2(0.0,  texel.y));

    // Determine recruitment rate (base or spawning-boosted)
    float recruitRate = RECRUIT_RATE;

    // Feature 3: Mass spawning events — every ~5000 ticks, 50-tick window
    bool isSpawning = (mod(tickF, 5000.0) < 50.0) && (u_tick > 0);
    // Spawning requires SST 27-29C (optimal range)
    bool sstOptimal = (sst >= 27.0 && sst <= 29.0);
    if (isSpawning && sstOptimal) {
        recruitRate *= 10.0;
    }

    // Accumulate recruitment from neighbors with higher coral and good health
    float totalRecruitment = 0.0;

    // Neighbor left
    float nCoralL = nL.r;
    float nHealthL = clamp(nL.a, 0.0, 1.0);
    if (nCoralL > coral && nHealthL > 0.3) {
        totalRecruitment += recruitRate * max(0.0, nCoralL - coral) * nHealthL;
    }
    // During spawning, also recruit from any cell with coral > 0.3
    if (isSpawning && sstOptimal && nCoralL > 0.3) {
        totalRecruitment += recruitRate * nCoralL * nHealthL * 0.1;
    }

    // Neighbor right
    float nCoralR = nR.r;
    float nHealthR = clamp(nR.a, 0.0, 1.0);
    if (nCoralR > coral && nHealthR > 0.3) {
        totalRecruitment += recruitRate * max(0.0, nCoralR - coral) * nHealthR;
    }
    if (isSpawning && sstOptimal && nCoralR > 0.3) {
        totalRecruitment += recruitRate * nCoralR * nHealthR * 0.1;
    }

    // Neighbor down
    float nCoralD = nD.r;
    float nHealthD = clamp(nD.a, 0.0, 1.0);
    if (nCoralD > coral && nHealthD > 0.3) {
        totalRecruitment += recruitRate * max(0.0, nCoralD - coral) * nHealthD;
    }
    if (isSpawning && sstOptimal && nCoralD > 0.3) {
        totalRecruitment += recruitRate * nCoralD * nHealthD * 0.1;
    }

    // Neighbor up
    float nCoralU = nU.r;
    float nHealthU = clamp(nU.a, 0.0, 1.0);
    if (nCoralU > coral && nHealthU > 0.3) {
        totalRecruitment += recruitRate * max(0.0, nCoralU - coral) * nHealthU;
    }
    if (isSpawning && sstOptimal && nCoralU > 0.3) {
        totalRecruitment += recruitRate * nCoralU * nHealthU * 0.1;
    }

    coral += totalRecruitment * u_dt;

    // ── Feature 4: Crown-of-Thorns Starfish (COTS) Outbreaks ──
    // COTS population encoded in algae channel upper range (algae > 0.5 = excess is COTS)
    float cotsPopulation = max(0.0, algae - 0.5);

    // COTS bloom when nutrient runoff is high (close to coast = terrestrial nutrients)
    if (coastDist < 0.05) {
        float nutrientLevel = 1.0 - coastDist / 0.05;
        // COTS reproduce in nutrient-rich water
        cotsPopulation += 0.002 * nutrientLevel * u_dt;
    }

    // COTS eat coral
    float cotsCoralLoss = cotsPopulation * COTS_CORAL_LOSS * u_dt;
    coral -= cotsCoralLoss;

    // COTS decline without food (when coral is low)
    if (coral < 0.2) {
        cotsPopulation *= COTS_DECAY;
    }

    // ── Algae dynamics ──
    // Algae grows when coral is low and invertebrate grazing is low
    float algaeSpace = max(1.0 - coral, 0.0);
    float grazing = ALGAE_GRAZING * inverts;
    float baseAlgae = min(algae, 0.5);  // true algae portion (below 0.5 threshold)
    baseAlgae += (ALGAE_GROWTH_RATE * algaeSpace - grazing) * u_dt;
    baseAlgae = clamp(baseAlgae, 0.0, 0.5);

    // Recombine: algae channel = true algae + COTS population in upper range
    cotsPopulation = clamp(cotsPopulation, 0.0, 0.5);
    algae = baseAlgae + cotsPopulation;

    // ── Feature 5: Seagrass Beds ──
    // On sandy substrate (shallow, low coral, low slope): algae channel repurposed as seagrass
    // Seagrass grows on flat sandy areas in shallow water (depth 2-10m)
    bool seagrassZone = (coral < 0.1) && (depth >= 2.0) && (depth <= 10.0)
                     && (localSlope < 0.15);

    if (seagrassZone) {
        // In seagrass zones, the algae channel represents seagrass instead
        float seagrass = baseAlgae;  // reinterpret current value as seagrass
        // Seagrass growth: favors shallow, flat, sandy substrate
        float depthSuitability = smoothstep(2.0, 4.0, depth) * smoothstep(10.0, 6.0, depth);
        float slopeSuitability = smoothstep(0.15, 0.0, localSlope);
        seagrass += SEAGRASS_GROWTH * depthSuitability * slopeSuitability * lightFactor * u_dt;
        seagrass = clamp(seagrass, 0.0, 0.5);

        // Seagrass stabilizes sediment — reduce turbidity effect locally
        rHealth += 0.001 * seagrass * u_dt;

        // Store seagrass in algae channel (COTS not present in seagrass zones)
        algae = seagrass;
    }

    // ── Invertebrate dynamics ──
    // Sustained by coral health + moderate wave energy
    float waveBonus = smoothstep(0.0, 0.5, waveHeight) * smoothstep(2.0, 0.5, waveHeight);
    float invertGrowth = INVERT_GROWTH_RATE * rHealth * (0.5 + 0.5 * waveBonus);
    inverts += (invertGrowth - INVERT_DECAY_RATE * inverts) * u_dt;

    // ── Reef health ──
    // Composite: 0.5*coral + 0.3*invertebrates - 0.3*algae
    // Also incorporate thermal stress memory
    float compositeHealth = 0.5 * coral + 0.3 * inverts - 0.3 * algae;
    // Blend with previous health for smooth transitions + stress memory
    rHealth = mix(rHealth, compositeHealth, 0.1);

    // If thermal stress is active, further reduce health
    if (thermalStress > 0.0) {
        rHealth -= thermalStress * 0.5 * u_dt;
    }

    // Clamp all channels
    coral   = clamp(coral,   0.0, 1.0);
    algae   = clamp(algae,   0.0, 1.0);
    inverts = clamp(inverts, 0.0, 1.0);
    rHealth = clamp(rHealth, 0.0, 1.0);

    // ── Encode morphology bias into invertebrate channel ──
    // Store morphBias in the third decimal place of inverts:
    // inverts is quantized to [0..0.99], morphBias adds 0.00X
    float invertsBase = floor(inverts * 100.0) / 100.0;
    float encodedInverts = invertsBase + morphBias * 0.01;
    encodedInverts = clamp(encodedInverts, 0.0, 1.0);

    imageStore(outTex, px, vec4(coral, algae, encodedInverts, rHealth));
}
)";
}

// ── Pelagic marine life shader ───────────────────────────────

std::string buildPelagicShaderBody() {
    return R"(
uniform sampler2D u_pelagic_prev;    // previous pelagic state
uniform sampler2D u_ocean_surface;   // SST (a), wave_height (b)
uniform sampler2D u_ocean_mid;       // mid-depth temperature (b)
uniform sampler2D u_reef;            // reef health (a), coral (r)
uniform float u_dt;
uniform int u_tick;

// Functional groups encoded in species_group (0-3)
const float GROUP_REEF_FEEDERS   = 0.0; // reef sharks, turtles
const float GROUP_SEAGRASS       = 1.0; // green turtles, dugong
const float GROUP_PELAGIC_PRED   = 2.0; // sharks, tuna
const float GROUP_BREED_MIGRANT  = 3.0; // humpback whales

const float MIGRATION_SPEED     = 0.2;
const float FEEDING_DECAY       = 0.002;
const float BASE_DENSITY_GROWTH = 0.001;
const float DENSITY_DECAY       = 0.0005;

// Hash for spatial variation (prefixed to avoid redefinition)
float pelagicHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_grid_res || px.y >= u_grid_res) return;

    vec2 uv = (vec2(px) + 0.5) / float(u_grid_res);
    float elev = elevation(px);

    // Only active in ocean cells
    if (elev >= 0.0) {
        imageStore(outTex, px, vec4(0.0));
        return;
    }

    float depth = -elev;
    vec2 texel = vec2(1.0 / float(u_grid_res));

    // Read previous state: visitor_density, species_group, migration_direction, feeding_activity
    vec4 prev = texture(u_pelagic_prev, uv);
    float density    = prev.r;
    float specGroup  = prev.g;
    float migDir     = prev.b;
    float feeding    = prev.a;

    // Initialize on first tick
    if (u_tick == 0) {
        density   = 0.02;
        specGroup = GROUP_PELAGIC_PRED;
        migDir    = 0.0;
        feeding   = 0.1;
    }

    // Read ocean surface: SST (channel a), wave_height (channel b)
    vec4 oceanSurf = texture(u_ocean_surface, uv);
    float sst = oceanSurf.a;
    float waveH = abs(oceanSurf.b);

    // Read reef: coral_cover (r), reef_health (a)
    vec4 reefData = texture(u_reef, uv);
    float reefHealth = reefData.a;
    float coralCover = reefData.r;

    // ── Seasonal modulation ──
    // One seasonal cycle per 5000 ticks, each group has different phase
    float tickF = float(u_tick);
    float season0 = sin(tickF * 6.2831853 / 5000.0);           // reef feeders
    float season1 = sin(tickF * 6.2831853 / 5000.0 + 1.57);   // seagrass (+PI/2)
    float season2 = sin(tickF * 6.2831853 / 5000.0 + 3.14);   // pelagic pred (+PI)
    float season3 = sin(tickF * 6.2831853 / 5000.0 + 4.71);   // breed migrants (+3PI/2)

    // ── Compute attraction for each group ──

    // Group 0: Reef feeders — attracted to healthy reef, shallow to moderate depth
    float attr0 = reefHealth * 0.6
        + coralCover * 0.3
        + smoothstep(50.0, 5.0, depth) * 0.3  // prefer shallow
        - smoothstep(25.0, 35.0, sst) * 0.2   // avoid extreme SST
        + 0.2 * (0.5 + 0.5 * season0);        // seasonal modulation
    // Optimal SST: 24-30
    attr0 *= smoothstep(18.0, 24.0, sst) * smoothstep(33.0, 30.0, sst);

    // Group 1: Seagrass grazers — shallow sandy substrate near reef
    float attr1 = smoothstep(20.0, 3.0, depth) * 0.5
        + reefHealth * 0.2
        + 0.2 * (0.5 + 0.5 * season1);
    // Optimal SST: 22-30
    attr1 *= smoothstep(18.0, 22.0, sst) * smoothstep(33.0, 30.0, sst);

    // Group 2: Pelagic predators — SST fronts, open water, reef edges
    float sstGrad = abs(
        texture(u_ocean_surface, uv + vec2(texel.x, 0)).a -
        texture(u_ocean_surface, uv - vec2(texel.x, 0)).a
    ) + abs(
        texture(u_ocean_surface, uv + vec2(0, texel.y)).a -
        texture(u_ocean_surface, uv - vec2(0, texel.y)).a
    );
    float attr2 = sstGrad * 2.0            // attracted to SST fronts
        + smoothstep(10.0, 100.0, depth) * 0.3  // prefer deeper water
        + 0.15 * reefHealth                      // visit reef edges
        + 0.2 * (0.5 + 0.5 * season2);
    // Optimal SST: 20-28
    attr2 *= smoothstep(15.0, 20.0, sst) * smoothstep(32.0, 28.0, sst);

    // Group 3: Breeding migrants — warm sheltered shallows, not feeding
    float coastDist = distToCoast(px);
    float shelter = smoothstep(0.2, 0.05, coastDist); // near coast = sheltered
    float attr3 = shelter * 0.4
        + smoothstep(50.0, 10.0, depth) * 0.3
        + 0.3 * (0.5 + 0.5 * season3);  // strongly seasonal
    // Optimal SST: 22-28
    attr3 *= smoothstep(18.0, 22.0, sst) * smoothstep(30.0, 28.0, sst);

    // ── Determine dominant species group ──
    float bestAttr = attr0;
    float bestGroup = GROUP_REEF_FEEDERS;
    if (attr1 > bestAttr) { bestAttr = attr1; bestGroup = GROUP_SEAGRASS; }
    if (attr2 > bestAttr) { bestAttr = attr2; bestGroup = GROUP_PELAGIC_PRED; }
    if (attr3 > bestAttr) { bestAttr = attr3; bestGroup = GROUP_BREED_MIGRANT; }

    // Smooth transition
    specGroup = mix(specGroup, bestGroup, 0.05);

    // ── Visitor density dynamics ──
    // Growth proportional to attraction, decay over time
    density += BASE_DENSITY_GROWTH * bestAttr * u_dt;
    density -= DENSITY_DECAY * density * u_dt;
    density = clamp(density, 0.0, 1.0);

    // ── Migration direction: bias toward higher attraction ──
    // Sample attraction in 4 cardinal directions, compute gradient
    // Use dominant group's attraction function for simplicity (use SST gradient + reef)
    float attrL = texture(u_reef, uv - vec2(texel.x, 0)).a
                + texture(u_ocean_surface, uv - vec2(texel.x, 0)).a * 0.02;
    float attrR = texture(u_reef, uv + vec2(texel.x, 0)).a
                + texture(u_ocean_surface, uv + vec2(texel.x, 0)).a * 0.02;
    float attrD = texture(u_reef, uv - vec2(0, texel.y)).a
                + texture(u_ocean_surface, uv - vec2(0, texel.y)).a * 0.02;
    float attrU = texture(u_reef, uv + vec2(0, texel.y)).a
                + texture(u_ocean_surface, uv + vec2(0, texel.y)).a * 0.02;

    float attrGradX = attrR - attrL;
    float attrGradY = attrU - attrD;
    float aGradLen = length(vec2(attrGradX, attrGradY));

    if (aGradLen > 0.001) {
        float angle = atan(attrGradY, attrGradX);
        migDir = mix(migDir, angle / 6.2831853 + 0.5, MIGRATION_SPEED);
    }

    // ── Feeding activity ──
    // Reef feeders and seagrass grazers feed near reef; pelagic predators at fronts
    // Breeding migrants do not feed (fasting in tropical waters)
    float roundedGroup = floor(specGroup + 0.5);
    float feedingInput = 0.0;
    if (roundedGroup == GROUP_REEF_FEEDERS) {
        feedingInput = 0.003 * reefHealth * coralCover;
    } else if (roundedGroup == GROUP_SEAGRASS) {
        feedingInput = 0.002 * smoothstep(20.0, 3.0, depth);
    } else if (roundedGroup == GROUP_PELAGIC_PRED) {
        feedingInput = 0.002 * sstGrad;
    } else {
        feedingInput = 0.0; // breeding migrants fast
    }

    feeding += feedingInput * u_dt;
    feeding -= FEEDING_DECAY * feeding * u_dt;
    feeding = clamp(feeding, 0.0, 1.0);

    imageStore(outTex, px, vec4(density, specGroup, migDir, feeding));
}
)";
}