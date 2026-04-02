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
    temp += VERT_MIX * (sst - temp) * u_dt;
    if (depth > 200.0) {
        temp += VERT_MIX * 0.5 * (deepTemp - temp) * u_dt;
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
uniform float u_dt;
uniform int u_tick;

const float FRICTION = 0.01;        // heavy damping — slow evolution
const float CORIOLIS = 0.00005;
const float PRESSURE_RELAX = 0.0005; // rate of relaxation toward pattern
const float TEMP_RELAX = 0.0002;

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
        } else if (u_display_mode == 2) {
            // Ocean mid: show current speed
            value = clamp(length(layerData.rg) / 1.0, 0.0, 1.0);
        } else if (u_display_mode == 3) {
            // Ocean deep: show sediment load
            value = clamp(layerData.b * 10.0, 0.0, 1.0);
        } else if (u_display_mode == 4) {
            // Atmo surface: show wind speed
            value = clamp(length(layerData.rg) / 10.0, 0.0, 1.0);
        } else if (u_display_mode == 5) {
            // Atmo mid: show cloud density
            value = clamp(layerData.a, 0.0, 1.0);
        } else if (u_display_mode == 6) {
            // Atmo upper: show pressure deviation from 1013
            value = clamp((layerData.b - 1000.0) / 26.0, 0.0, 1.0);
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
