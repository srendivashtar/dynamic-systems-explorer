// bee_shaders.cpp  --  GPU shaders for the Bee Colony Simulator
// All GLSL functions prefixed with 'bee' to avoid name collisions.
// Float-only (no double). Raw-string splits via )" R"( for MSVC.

#include "bee_colony.h"
#include <sstream>

// =====================================================================
// Shared preamble -- GLSL 430 header, noise, constants
// =====================================================================

std::string buildBeeShaderPreamble(int hiveSize, int maxBees) {
    std::ostringstream s;
    s << "#version 430\n\n";
    s << "const float HIVE_RES = " << hiveSize << ".0;\n";
    s << "const int   MAX_BEES = " << maxBees << ";\n\n";
    s << R"(
// ── Bee-prefixed noise helpers ──────────────────────────────────

float beeHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float beeHash1(float p) {
    return fract(sin(p * 127.1) * 43758.5453);
}

float beeNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = beeHash(i);
    float b = beeHash(i + vec2(1.0, 0.0));
    float c = beeHash(i + vec2(0.0, 1.0));
    float d = beeHash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float beeFbm(vec2 p, int octaves) {
    float value = 0.0;
    float amplitude = 0.5;
    float frequency = 1.0;
    for (int i = 0; i < octaves; i++) {
        value += amplitude * beeNoise(p * frequency);
        frequency *= 2.0;
        amplitude *= 0.5;
    }
    return value;
}

// ── Role IDs ────────────────────────────────────────────────────
const float BEE_ROLE_FORAGER = 0.0;
const float BEE_ROLE_NURSE   = 1.0;
const float BEE_ROLE_BUILDER = 2.0;
const float BEE_ROLE_GUARD   = 3.0;
const float BEE_ROLE_HEATER  = 4.0;
const float BEE_ROLE_SCOUT   = 5.0;
const float BEE_ROLE_QUEEN   = 6.0;
const float BEE_ROLE_DRONE   = 7.0;
const float BEE_ROLE_LARVA   = 8.0;

// ── Cell types (stored in hive grid R channel) ──────────────────
const float CELL_EMPTY      = 0.0;
const float CELL_WAX_COMB   = 0.1;
const float CELL_HONEY      = 0.2;
const float CELL_POLLEN     = 0.4;
const float CELL_BROOD_EGG  = 0.6;
const float CELL_BROOD_LARVA= 0.65;
const float CELL_BROOD_PUPA = 0.7;
const float CELL_ROYAL_JELLY= 0.8;
const float CELL_WAX_CAP    = 1.0;

// ── State IDs (generic, meaning depends on role) ────────────────
const float STATE_IDLE       = 0.0;
const float STATE_STEP1      = 1.0;
const float STATE_STEP2      = 2.0;
const float STATE_STEP3      = 3.0;
const float STATE_STEP4      = 4.0;
const float STATE_STEP5      = 5.0;

// ── Flags (packed in bee.flags) ─────────────────────────────────
// bit0 = outside_hive, bit1 = has_target, bit2 = alive
const float FLAG_OUTSIDE     = 1.0;
const float FLAG_HAS_TARGET  = 2.0;
const float FLAG_ALIVE       = 4.0;

// ── Helpers ─────────────────────────────────────────────────────
bool beeTestFlag(float flags, float bit) {
    return mod(floor(flags / bit), 2.0) >= 1.0;
}

float beeSetFlag(float flags, float bit) {
    if (!beeTestFlag(flags, bit)) return flags + bit;
    return flags;
}

float beeClearFlag(float flags, float bit) {
    if (beeTestFlag(flags, bit)) return flags - bit;
    return flags;
}

bool beeCellMatch(float cellType, float target) {
    return abs(cellType - target) < 0.01;
}

)";
    return s.str();
}

// =====================================================================
// Hive grid update compute shader
// =====================================================================

std::string buildHiveUpdateShaderBody() {
    return R"(
layout(local_size_x = 16, local_size_y = 16) in;
layout(rgba32f, binding = 0) uniform image2D u_hive_out;

uniform sampler2D u_hive_prev;   // ping-pong input
uniform int       u_tick;
uniform float     u_outside_temp; // ambient outside temperature
uniform int       u_varroa_active; // 1 if varroa mite is active

// ── Read hive cell at integer coords ────────────────────────────
vec4 beeReadCell(ivec2 px) {
    vec2 uv = (vec2(px) + 0.5) / HIVE_RES;
    return texture(u_hive_prev, uv);
}

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= int(HIVE_RES) || px.y >= int(HIVE_RES)) return;

    vec4 cell = beeReadCell(px);
    float cellType = cell.r;
    float fillDev  = cell.g;   // fill level or development stage
    float temp     = cell.b;   // temperature in Celsius
    float age      = cell.a;   // ticks since last state change

)" R"(

    // ── TEMPERATURE DIFFUSION ───────────────────────────────────
    // Average with 4 neighbors (von Neumann), lose heat at edges
    float tSum = 0.0;
    float tCount = 0.0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            if (dx == 0 && dy == 0) continue;
            if (abs(dx) + abs(dy) > 1) continue; // skip diagonals
            ivec2 np = px + ivec2(dx, dy);
            if (np.x >= 0 && np.x < int(HIVE_RES) &&
                np.y >= 0 && np.y < int(HIVE_RES)) {
                tSum += beeReadCell(np).b;
                tCount += 1.0;
            }
        }
    }
    // Blend with neighbors (diffusion coefficient 0.1)
    if (tCount > 0.0) {
        float neighborAvg = tSum / tCount;
        temp = mix(temp, neighborAvg, 0.1);
    }

    // Edge heat loss: cells near grid boundary drift toward outside temp
    float edgeDist = min(min(float(px.x), float(px.y)),
                         min(HIVE_RES - 1.0 - float(px.x),
                             HIVE_RES - 1.0 - float(px.y)));
    float edgeFactor = smoothstep(20.0, 0.0, edgeDist); // strong within 20 cells of edge
    temp = mix(temp, u_outside_temp, edgeFactor * 0.05);

    // Natural heat dissipation — slow drift toward outside
    temp = mix(temp, u_outside_temp, 0.001);

    // Clamp temperature to sensible range
    temp = clamp(temp, -10.0, 50.0);

)" R"(

    // ── BROOD DEVELOPMENT ───────────────────────────────────────
    // Egg -> Larva -> Pupa advancement based on temperature and age
    // Varroa mite increases larva mortality by 50%

    // Egg stage (type ~0.6): 50 ticks at >30C, else stalls (no age advance)
    if (beeCellMatch(cellType, CELL_BROOD_EGG)) {
        if (temp > 30.0) {
            age += 1.0;  // only advance if warm enough
        }
        // Stall: age does not advance if too cold
        if (age >= 50.0) {
            cellType = CELL_BROOD_LARVA;
            fillDev = 0.0;   // reset development for larva stage
            age = 0.0;
        }
    }
    // Larva stage (type ~0.65): needs nurse feeding (development advanced by bees)
    // duration 100 ticks, development must reach 0.5+ for healthy growth
    else if (beeCellMatch(cellType, CELL_BROOD_LARVA)) {
        age += 1.0;
        // Passive slow development even without nurse (very slow)
        if (temp > 28.0) {
            fillDev += 0.001;
        }

        // Varroa mite: 50% chance of larva death per tick (checked sparsely)
        if (u_varroa_active > 0 && age > 10.0) {
            float deathChance = beeHash(vec2(float(px.x) + float(u_tick) * 0.1,
                                             float(px.y) + float(u_tick) * 0.07));
            if (deathChance > 0.998) {
                // Larva dies — revert to empty comb
                cellType = CELL_WAX_COMB;
                fillDev = 0.0;
                age = 0.0;
            }
        }

        if (beeCellMatch(cellType, CELL_BROOD_LARVA) && age >= 100.0 && fillDev >= 0.5) {
            cellType = CELL_BROOD_PUPA;
            fillDev = 0.0;
            age = 0.0;
        }
    }
    // Pupa stage (type ~0.7): 150 ticks at >32C, sealed under wax cap
    else if (beeCellMatch(cellType, CELL_BROOD_PUPA)) {
        age += 1.0;
        if (temp > 32.0) {
            fillDev += 1.0 / 150.0; // advance toward 1.0 over 150 ticks
        }
        // Pupa does NOT advance if temperature is below 32C (stalls)
        if (fillDev >= 1.0) {
            // Bee emerges! Convert cell back to empty comb
            // (new bee will be spawned by the bee behaviour shader via slot recycling)
            cellType = CELL_WAX_COMB;
            fillDev = 0.0;
            age = 0.0;
        }
    }

)" R"(

    // ── HONEY CURING ────────────────────────────────────────────
    // Nectar deposited by foragers slowly cures into honey
    // Fill level increases as water evaporates
    else if (beeCellMatch(cellType, CELL_HONEY)) {
        age += 1.0;
        // Curing: very slow fill increase (nectar -> honey concentration)
        if (fillDev < 1.0) {
            float curingRate = 0.0005;
            // Warmer temperatures cure faster
            curingRate *= smoothstep(20.0, 35.0, temp);
            fillDev = min(fillDev + curingRate, 1.0);
        }
    }

    // ── POLLEN CELL AGING ───────────────────────────────────────
    else if (beeCellMatch(cellType, CELL_POLLEN)) {
        age += 1.0;
    }

    // ── WAX COMB / EMPTY AGING ──────────────────────────────────
    else if (beeCellMatch(cellType, CELL_WAX_COMB) ||
             beeCellMatch(cellType, CELL_EMPTY)) {
        age += 1.0;
    }

    // ── WAX CAP AGING ───────────────────────────────────────────
    else if (beeCellMatch(cellType, CELL_WAX_CAP)) {
        age += 1.0;
    }

    // ── ROYAL JELLY AGING ───────────────────────────────────────
    else if (beeCellMatch(cellType, CELL_ROYAL_JELLY)) {
        age += 1.0;
    }

    imageStore(u_hive_out, px, vec4(cellType, fillDev, temp, age));
}
)";
}

// =====================================================================
// Bee behaviour compute shader — one thread per bee
// =====================================================================

std::string buildBeeBehaviourShaderBody() {
    std::ostringstream s;
    s << R"(
layout(local_size_x = 256) in;

// ── Bee SSBO (read/write) ───────────────────────────────────────
// 48 bytes per bee = 3 vec4s
struct BeeDat {
    vec2  pos;
    vec2  vel;
    float role;
    float state;
    float energy;
    float carried;
    float target_x;
    float target_y;
    float age;
    float flags;
};

layout(std430, binding = 0) buffer BeeBuffer {
    vec4 beeData[];   // 3 vec4s per bee
};

// ── Flower patch SSBO (read only) ───────────────────────────────
struct FlowerPatch {
    vec2  pos;
    float nectar;
    float pollen;
    float quality;
    float known;      // 1.0 if discovered by scout
    float _pad0;
    float _pad1;
};

layout(std430, binding = 1) buffer FlowerBuffer {
    vec4 flowerData[];  // 2 vec4s per patch
};

// ── Hive grid (read via sampler) ────────────────────────────────
uniform sampler2D u_hive;

// ── Output hive modifications ───────────────────────────────────
layout(rgba32f, binding = 0) uniform image2D u_hive_out;

uniform int   u_tick;
uniform int   u_bee_count;
uniform float u_target_temp;
uniform int   u_flower_count;
uniform float u_forager_range;
uniform float u_guard_aggression;

// Phase 2-3 uniforms
uniform int   u_is_raining;       // 1 if raining (prevents foraging)
uniform int   u_season;           // 0=spring, 1=summer, 2=autumn, 3=winter
uniform float u_drone_production; // 0=off, 1=on
uniform float u_forager_pct;      // normalized role percentages (0-1)
uniform float u_nurse_pct;
uniform float u_builder_pct;
uniform float u_guard_pct;
uniform float u_heater_pct;

)" R"(

// ── Pack / unpack bee from SSBO ─────────────────────────────────

BeeDat beeLoad(int idx) {
    BeeDat b;
    int base = idx * 3;
    vec4 v0 = beeData[base + 0];
    vec4 v1 = beeData[base + 1];
    vec4 v2 = beeData[base + 2];
    b.pos      = v0.xy;
    b.vel      = v0.zw;
    b.role     = v1.x;
    b.state    = v1.y;
    b.energy   = v1.z;
    b.carried  = v1.w;
    b.target_x = v2.x;
    b.target_y = v2.y;
    b.age      = v2.z;
    b.flags    = v2.w;
    return b;
}

void beeStore(int idx, BeeDat b) {
    int base = idx * 3;
    beeData[base + 0] = vec4(b.pos, b.vel);
    beeData[base + 1] = vec4(b.role, b.state, b.energy, b.carried);
    beeData[base + 2] = vec4(b.target_x, b.target_y, b.age, b.flags);
}

// ── Read flower patch ───────────────────────────────────────────

FlowerPatch beeLoadFlower(int idx) {
    FlowerPatch fp;
    int base = idx * 2;
    vec4 v0 = flowerData[base + 0];
    vec4 v1 = flowerData[base + 1];
    fp.pos     = v0.xy;
    fp.nectar  = v0.z;
    fp.pollen  = v0.w;
    fp.quality = v1.x;
    fp.known   = v1.y;
    fp._pad0   = 0.0;
    fp._pad1   = 0.0;
    return fp;
}

// ── Read hive cell at grid position ─────────────────────────────

vec4 beeReadHive(vec2 gridPos) {
    vec2 uv = (gridPos + 0.5) / HIVE_RES;
    uv = clamp(uv, vec2(0.0), vec2(1.0));
    return texture(u_hive, uv);
}

// ── Write hive cell modification ────────────────────────────────

void beeWriteHive(ivec2 px, vec4 val) {
    if (px.x >= 0 && px.x < int(HIVE_RES) &&
        px.y >= 0 && px.y < int(HIVE_RES)) {
        imageStore(u_hive_out, px, val);
    }
}

)" R"(

// ── Steering: compute velocity adjustment toward target ─────────

vec2 beeSteer(vec2 pos, vec2 target, vec2 vel, float maxSpeed) {
    vec2 desired = target - pos;
    float dist = length(desired);
    if (dist < 0.01) return vec2(0.0);
    desired = normalize(desired) * maxSpeed;
    vec2 steer = desired - vel;
    float steerLen = length(steer);
    if (steerLen > 0.5) steer = normalize(steer) * 0.5; // limit steering force
    return steer;
}

// ── Hive entrance position (bottom center of hive) ─────────────

vec2 beeHiveEntrance() {
    return vec2(HIVE_RES * 0.5, HIVE_RES - 5.0);
}

// ── Hive center (center of initial comb block) ─────────────────

vec2 beeHiveCenter() {
    return vec2(HIVE_RES * 0.5, HIVE_RES * 0.5);
}

// ── Random wander offset using tick + bee index ─────────────────

vec2 beeWander(int idx, int tick) {
    float a = beeHash(vec2(float(idx) * 1.13, float(tick) * 0.37)) * 6.2832;
    float r = beeHash(vec2(float(idx) * 2.71, float(tick) * 0.19)) * 2.0;
    return vec2(cos(a), sin(a)) * r;
}

// ── Search nearby hive cells for a given type ───────────────────
// Returns cell position or (-1,-1) if not found
vec2 beeFindNearbyCell(vec2 pos, float targetType, int radius) {
    vec2 bestPos = vec2(-1.0);
    float bestDist = 99999.0;
    ivec2 center = ivec2(floor(pos));
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = -radius; dx <= radius; dx++) {
            ivec2 cp = center + ivec2(dx, dy);
            if (cp.x < 0 || cp.x >= int(HIVE_RES) ||
                cp.y < 0 || cp.y >= int(HIVE_RES)) continue;
            vec4 c = beeReadHive(vec2(cp));
            if (beeCellMatch(c.r, targetType)) {
                float d = length(vec2(cp) - pos);
                if (d < bestDist) {
                    bestDist = d;
                    bestPos = vec2(cp) + 0.5;
                }
            }
        }
    }
    return bestPos;
}

)" R"(

// ── Search for empty/partial honey cell to deposit into ─────────
vec2 beeFindDepositCell(vec2 pos, int radius) {
    vec2 bestPos = vec2(-1.0);
    float bestDist = 99999.0;
    ivec2 center = ivec2(floor(pos));
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = -radius; dx <= radius; dx++) {
            ivec2 cp = center + ivec2(dx, dy);
            if (cp.x < 0 || cp.x >= int(HIVE_RES) ||
                cp.y < 0 || cp.y >= int(HIVE_RES)) continue;
            vec4 c = beeReadHive(vec2(cp));
            // Accept empty comb or partial honey cell
            bool emptySlot = beeCellMatch(c.r, CELL_WAX_COMB) && c.g < 0.01;
            bool partialHoney = beeCellMatch(c.r, CELL_HONEY) && c.g < 0.9;
            if (emptySlot || partialHoney) {
                float d = length(vec2(cp) - pos);
                if (d < bestDist) {
                    bestDist = d;
                    bestPos = vec2(cp) + 0.5;
                }
            }
        }
    }
    return bestPos;
}

// ── Search for coldest brood cell below target temp ─────────────
vec2 beeFindColdBroodCell(vec2 pos, float targetT, int radius) {
    vec2 bestPos = vec2(-1.0);
    float coldest = targetT;
    ivec2 center = ivec2(floor(pos));
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = -radius; dx <= radius; dx++) {
            ivec2 cp = center + ivec2(dx, dy);
            if (cp.x < 0 || cp.x >= int(HIVE_RES) ||
                cp.y < 0 || cp.y >= int(HIVE_RES)) continue;
            vec4 c = beeReadHive(vec2(cp));
            bool isBrood = beeCellMatch(c.r, CELL_BROOD_EGG) ||
                           beeCellMatch(c.r, CELL_BROOD_LARVA) ||
                           beeCellMatch(c.r, CELL_BROOD_PUPA);
            if (isBrood && c.b < coldest) {
                coldest = c.b;
                bestPos = vec2(cp) + 0.5;
            }
        }
    }
    return bestPos;
}

)" R"(

// ── Search for empty cell adjacent to existing comb ─────────────
vec2 beeFindBuildSite(vec2 pos, int radius) {
    vec2 bestPos = vec2(-1.0);
    float bestDist = 99999.0;
    ivec2 center = ivec2(floor(pos));
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = -radius; dx <= radius; dx++) {
            ivec2 cp = center + ivec2(dx, dy);
            if (cp.x < 0 || cp.x >= int(HIVE_RES) ||
                cp.y < 0 || cp.y >= int(HIVE_RES)) continue;
            vec4 c = beeReadHive(vec2(cp));
            if (!beeCellMatch(c.r, CELL_EMPTY)) continue;
            // Must be adjacent to at least one comb cell
            bool adjComb = false;
            for (int ny = -1; ny <= 1; ny++) {
                for (int nx = -1; nx <= 1; nx++) {
                    if (nx == 0 && ny == 0) continue;
                    ivec2 np = cp + ivec2(nx, ny);
                    if (np.x < 0 || np.x >= int(HIVE_RES) ||
                        np.y < 0 || np.y >= int(HIVE_RES)) continue;
                    vec4 nc = beeReadHive(vec2(np));
                    if (!beeCellMatch(nc.r, CELL_EMPTY)) {
                        adjComb = true;
                    }
                }
            }
            if (adjComb) {
                float d = length(vec2(cp) - pos);
                if (d < bestDist) {
                    bestDist = d;
                    bestPos = vec2(cp) + 0.5;
                }
            }
        }
    }
    return bestPos;
}

)" R"(

// ── Find known flower patch for forager ─────────────────────────
int beeFindKnownFlower(int beeIdx) {
    int best = -1;
    float bestQ = -1.0;
    for (int i = 0; i < u_flower_count; i++) {
        FlowerPatch fp = beeLoadFlower(i);
        if (fp.known >= 1.0 && fp.nectar > 0.01) {
            float q = fp.quality * fp.nectar;
            // Add slight randomness per bee so they spread out
            q += beeHash(vec2(float(beeIdx), float(i))) * 0.2;
            if (q > bestQ) {
                bestQ = q;
                best = i;
            }
        }
    }
    return best;
}

// ═════════════════════════════════════════════════════════════════
// ROLE-SPECIFIC STATE MACHINES
// ═════════════════════════════════════════════════════════════════

)" R"(

// ── FORAGER ─────────────────────────────────────────────────────
// States: 0=idle, 1=flying_out, 2=collecting, 3=flying_home, 4=depositing

BeeDat beeForagerUpdate(BeeDat b, int idx) {
    b.energy -= 0.001; // highest energy cost while active

    if (b.state == STATE_IDLE) {
        // Rain or winter: stay in hive, wander idle
        if (u_is_raining > 0 || u_season == 3) {
            vec2 center = beeHiveCenter();
            b.vel += beeSteer(b.pos, center + beeWander(idx, u_tick) * 10.0, b.vel, 0.3);
            b.energy -= 0.0002; // lower idle cost
            return b;
        }
        // Pick known flower patch (prefer known) or random direction
        int fi = beeFindKnownFlower(idx);
        if (fi >= 0) {
            FlowerPatch fp = beeLoadFlower(fi);
            b.target_x = fp.pos.x;
            b.target_y = fp.pos.y;
            b.flags = beeSetFlag(b.flags, FLAG_HAS_TARGET);
        } else {
            // Random direction outside hive
            float a = beeHash(vec2(float(idx), float(u_tick))) * 6.2832;
            float dist = 100.0 + beeHash(vec2(float(idx) * 3.1, float(u_tick))) * u_forager_range;
            vec2 entrance = beeHiveEntrance();
            b.target_x = entrance.x + cos(a) * dist;
            b.target_y = entrance.y + sin(a) * dist;
            b.flags = beeSetFlag(b.flags, FLAG_HAS_TARGET);
        }
        b.state = STATE_STEP1; // flying_out
    }
    else if (b.state == STATE_STEP1) {
        // Flying out toward target at speed 2.0
        b.flags = beeSetFlag(b.flags, FLAG_OUTSIDE);
        vec2 target = vec2(b.target_x, b.target_y);
        b.vel += beeSteer(b.pos, target, b.vel, 2.0);
        float dist = length(target - b.pos);
        if (dist < 3.0) {
            b.state = STATE_STEP2; // collecting
            b.carried = 0.0;
        }
    }
    else if (b.state == STATE_STEP2) {
        // Collecting: fill carried over 10 ticks
        b.carried += 0.1;
        if (b.carried >= 1.0) {
            b.carried = 1.0;
            b.state = STATE_STEP3; // flying_home
            vec2 entrance = beeHiveEntrance();
            b.target_x = entrance.x;
            b.target_y = entrance.y;
        }
    }
    else if (b.state == STATE_STEP3) {
        // Flying home to hive entrance
        vec2 entrance = vec2(b.target_x, b.target_y);
        b.vel += beeSteer(b.pos, entrance, b.vel, 2.0);
        float dist = length(entrance - b.pos);
        if (dist < 5.0) {
            b.flags = beeClearFlag(b.flags, FLAG_OUTSIDE);
            b.state = STATE_STEP4; // depositing
        }
    }
    else if (b.state == STATE_STEP4) {
        // Walk to nearest empty/partial honey cell and deposit
        vec2 dep = beeFindDepositCell(b.pos, 10);
        if (dep.x >= 0.0) {
            b.vel += beeSteer(b.pos, dep, b.vel, 1.0);
            float dist = length(dep - b.pos);
            if (dist < 1.5) {
                // Deposit nectar into cell
                ivec2 cellPx = ivec2(floor(dep));
                vec4 cell = beeReadHive(dep);
                float newType = CELL_HONEY;
                float newFill = min(cell.g + b.carried * 0.5, 1.0);
                beeWriteHive(cellPx, vec4(newType, newFill, cell.b, 0.0));
                b.carried = 0.0;
                b.state = STATE_IDLE;
            }
        } else {
            // No cell found, idle and retry
            b.state = STATE_IDLE;
        }
    }
    return b;
}

)" R"(

// ── NURSE ───────────────────────────────────────────────────────
// States: 0=idle, 1=finding_larva, 2=feeding

BeeDat beeNurseUpdate(BeeDat b, int idx) {
    b.energy -= 0.0003;

    if (b.state == STATE_IDLE) {
        // Wander near brood area
        vec2 wander = beeWander(idx, u_tick);
        b.vel += wander * 0.1;
        // Occasionally transition to finding larva
        if (beeHash(vec2(float(idx), float(u_tick) * 0.1)) > 0.9) {
            b.state = STATE_STEP1; // finding_larva
        }
    }
    else if (b.state == STATE_STEP1) {
        // Find nearest brood cell with low development
        vec2 larvaPos = vec2(-1.0);
        float bestDist = 99999.0;
        ivec2 center = ivec2(floor(b.pos));
        for (int dy = -8; dy <= 8; dy++) {
            for (int dx = -8; dx <= 8; dx++) {
                ivec2 cp = center + ivec2(dx, dy);
                if (cp.x < 0 || cp.x >= int(HIVE_RES) ||
                    cp.y < 0 || cp.y >= int(HIVE_RES)) continue;
                vec4 c = beeReadHive(vec2(cp));
                bool isBroodLarva = beeCellMatch(c.r, CELL_BROOD_LARVA);
                if (isBroodLarva && c.g < 0.5) {
                    float d = length(vec2(cp) - b.pos);
                    if (d < bestDist) {
                        bestDist = d;
                        larvaPos = vec2(cp) + 0.5;
                    }
                }
            }
        }
        if (larvaPos.x >= 0.0) {
            b.target_x = larvaPos.x;
            b.target_y = larvaPos.y;
            b.flags = beeSetFlag(b.flags, FLAG_HAS_TARGET);
            b.state = STATE_STEP2; // feeding
        } else {
            b.state = STATE_IDLE; // nothing found
        }
    }
    else if (b.state == STATE_STEP2) {
        // Move to brood cell and feed
        vec2 target = vec2(b.target_x, b.target_y);
        b.vel += beeSteer(b.pos, target, b.vel, 1.0);
        float dist = length(target - b.pos);
        if (dist < 1.5) {
            // Feed the larva: advance its development
            ivec2 cellPx = ivec2(floor(target));
            vec4 cell = beeReadHive(target);
            if (beeCellMatch(cell.r, CELL_BROOD_LARVA)) {
                float newDev = min(cell.g + 0.02, 1.0);
                beeWriteHive(cellPx, vec4(cell.r, newDev, cell.b, cell.a));
            }
            b.state = STATE_IDLE;
            b.flags = beeClearFlag(b.flags, FLAG_HAS_TARGET);
        }
    }
    return b;
}

)" R"(

// ── BUILDER ─────────────────────────────────────────────────────
// States: 0=idle, 1=finding_site, 2=building

BeeDat beeBuilderUpdate(BeeDat b, int idx) {
    b.energy -= 0.0005;

    if (b.state == STATE_IDLE) {
        // Wander near hive edge
        vec2 wander = beeWander(idx, u_tick);
        b.vel += wander * 0.1;
        if (beeHash(vec2(float(idx) * 1.7, float(u_tick) * 0.13)) > 0.85) {
            b.state = STATE_STEP1; // finding_site
        }
    }
    else if (b.state == STATE_STEP1) {
        // Find empty cell adjacent to existing comb
        vec2 site = beeFindBuildSite(b.pos, 12);
        if (site.x >= 0.0) {
            b.target_x = site.x;
            b.target_y = site.y;
            b.flags = beeSetFlag(b.flags, FLAG_HAS_TARGET);
            b.state = STATE_STEP2; // building
        } else {
            b.state = STATE_IDLE;
        }
    }
    else if (b.state == STATE_STEP2) {
        // Move to site and build
        vec2 target = vec2(b.target_x, b.target_y);
        b.vel += beeSteer(b.pos, target, b.vel, 1.0);
        float dist = length(target - b.pos);
        if (dist < 1.5) {
            // Check if there's nearby honey to consume for wax production
            vec2 honeyPos = beeFindNearbyCell(b.pos, CELL_HONEY, 8);
            if (honeyPos.x >= 0.0) {
                // Consume honey for wax
                ivec2 hpx = ivec2(floor(honeyPos));
                vec4 hcell = beeReadHive(honeyPos);
                float newFill = max(hcell.g - 0.01, 0.0);
                beeWriteHive(hpx, vec4(hcell.r, newFill, hcell.b, hcell.a));

                // Build wax comb
                ivec2 cellPx = ivec2(floor(target));
                beeWriteHive(cellPx, vec4(CELL_WAX_COMB, 0.0, 30.0, 0.0));
            }
            b.state = STATE_IDLE;
            b.flags = beeClearFlag(b.flags, FLAG_HAS_TARGET);
        }
    }
    return b;
}

)" R"(

// ── GUARD ───────────────────────────────────────────────────────
// States: 0=patrolling, 1=alerting, 2=attacking

BeeDat beeGuardUpdate(BeeDat b, int idx) {
    b.energy -= 0.0004;

    if (b.state == STATE_IDLE) {
        // Patrol near hive entrance
        vec2 entrance = beeHiveEntrance();
        vec2 patrolTarget = entrance + beeWander(idx, u_tick) * 10.0;
        b.vel += beeSteer(b.pos, patrolTarget, b.vel, 0.8);

        // Simple threat detection placeholder: check if edge cells have anomalies
        // (Full predator system handled by CPU; guards react to u_tick-based events)
        float threatCheck = beeHash(vec2(float(u_tick) * 0.01, float(idx)));
        if (threatCheck > 0.998) {
            b.state = STATE_STEP1; // alerting
        }
    }
    else if (b.state == STATE_STEP1) {
        // Alert state: move toward entrance aggressively
        vec2 entrance = beeHiveEntrance();
        b.vel += beeSteer(b.pos, entrance, b.vel, 1.5);
        float dist = length(entrance - b.pos);
        if (dist < 8.0) {
            b.state = STATE_STEP2; // attacking
        }
        // Timeout back to patrol after 50 ticks
        if (beeHash(vec2(float(u_tick), float(idx) * 7.3)) > 0.98) {
            b.state = STATE_IDLE;
        }
    }
    else if (b.state == STATE_STEP2) {
        // Attacking: hold position near entrance
        vec2 entrance = beeHiveEntrance();
        vec2 guardPos = entrance + beeWander(idx, u_tick) * 5.0;
        b.vel += beeSteer(b.pos, guardPos, b.vel, 1.2);
        b.energy -= 0.001; // extra energy cost when attacking
        // Return to patrol after some ticks
        if (beeHash(vec2(float(u_tick) * 0.5, float(idx))) > 0.95) {
            b.state = STATE_IDLE;
        }
    }
    return b;
}

)" R"(

// ── HEATER ──────────────────────────────────────────────────────
// States: 0=idle, 1=finding_cold, 2=heating

BeeDat beeHeaterUpdate(BeeDat b, int idx) {
    b.energy -= 0.0005;

    if (b.state == STATE_IDLE) {
        // Check brood area temperatures
        vec2 coldCell = beeFindColdBroodCell(b.pos, u_target_temp, 12);
        if (coldCell.x >= 0.0) {
            b.target_x = coldCell.x;
            b.target_y = coldCell.y;
            b.flags = beeSetFlag(b.flags, FLAG_HAS_TARGET);
            b.state = STATE_STEP1; // finding_cold
        } else {
            // Wander near brood area
            vec2 center = beeHiveCenter();
            vec2 wTarget = center + beeWander(idx, u_tick) * 15.0;
            b.vel += beeSteer(b.pos, wTarget, b.vel, 0.5);
        }
    }
    else if (b.state == STATE_STEP1) {
        // Move to coldest brood cell
        vec2 target = vec2(b.target_x, b.target_y);
        b.vel += beeSteer(b.pos, target, b.vel, 1.0);
        float dist = length(target - b.pos);
        if (dist < 1.5) {
            b.state = STATE_STEP2; // heating
        }
    }
    else if (b.state == STATE_STEP2) {
        // At cell: increase temperature by 0.1 per tick toward target
        ivec2 cellPx = ivec2(floor(vec2(b.target_x, b.target_y)));
        vec4 cell = beeReadHive(vec2(b.target_x, b.target_y));
        float newTemp = min(cell.b + 0.1, u_target_temp);
        beeWriteHive(cellPx, vec4(cell.r, cell.g, newTemp, cell.a));

        // Once heated to target, go idle and find next cold cell
        if (newTemp >= u_target_temp - 0.5) {
            b.state = STATE_IDLE;
            b.flags = beeClearFlag(b.flags, FLAG_HAS_TARGET);
        }
    }
    return b;
}

)" R"(

// ── SCOUT ───────────────────────────────────────────────────────
// States: 0=idle, 1=exploring, 2=reporting

BeeDat beeScoutUpdate(BeeDat b, int idx) {
    b.energy -= 0.0015; // long flights, highest cost

    if (b.state == STATE_IDLE) {
        // Rain or winter: stay in hive
        if (u_is_raining > 0 || u_season == 3) {
            vec2 center = beeHiveCenter();
            b.vel += beeSteer(b.pos, center + beeWander(idx, u_tick) * 10.0, b.vel, 0.3);
            b.energy -= 0.0003;
            return b;
        }
        // Leave hive, pick random direction
        vec2 entrance = beeHiveEntrance();
        float a = beeHash(vec2(float(idx) * 2.3, float(u_tick) * 0.07)) * 6.2832;
        float dist = 150.0 + beeHash(vec2(float(idx), float(u_tick))) * 350.0;
        b.target_x = entrance.x + cos(a) * dist;
        b.target_y = entrance.y + sin(a) * dist;
        b.flags = beeSetFlag(b.flags, FLAG_HAS_TARGET);
        b.flags = beeSetFlag(b.flags, FLAG_OUTSIDE);
        b.state = STATE_STEP1; // exploring
    }
    else if (b.state == STATE_STEP1) {
        // Fly outward at speed 3.0 (fastest)
        vec2 target = vec2(b.target_x, b.target_y);
        b.vel += beeSteer(b.pos, target, b.vel, 3.0);
        float dist = length(target - b.pos);

        // Check if near any unknown flower patch
        bool foundFlower = false;
        for (int i = 0; i < u_flower_count; i++) {
            FlowerPatch fp = beeLoadFlower(i);
            if (fp.known < 1.0) {
                float d = length(fp.pos - b.pos);
                if (d < 20.0) {
                    // Mark flower as known (write back to SSBO)
                    int fbase = i * 2;
                    vec4 fv1 = flowerData[fbase + 1];
                    fv1.y = 1.0; // known = 1.0
                    flowerData[fbase + 1] = fv1;
                    foundFlower = true;
                }
            }
        }

        // Once near target or found flower, head home
        if (dist < 5.0 || foundFlower) {
            b.state = STATE_STEP2; // reporting
            vec2 entrance = beeHiveEntrance();
            b.target_x = entrance.x;
            b.target_y = entrance.y;
        }
    }
    else if (b.state == STATE_STEP2) {
        // Return to hive
        vec2 entrance = vec2(b.target_x, b.target_y);
        b.vel += beeSteer(b.pos, entrance, b.vel, 3.0);
        float dist = length(entrance - b.pos);
        if (dist < 5.0) {
            b.flags = beeClearFlag(b.flags, FLAG_OUTSIDE);
            b.flags = beeClearFlag(b.flags, FLAG_HAS_TARGET);
            b.state = STATE_IDLE;
        }
    }
    return b;
}

)" R"(

// ── QUEEN ───────────────────────────────────────────────────────
// States: 0=laying, 1=resting

BeeDat beeQueenUpdate(BeeDat b, int idx) {
    b.energy -= 0.0002; // low base cost, nurses feed her

    if (b.state == STATE_IDLE) {
        // Laying: walk to empty comb cell, lay egg every 5 ticks
        if (mod(float(u_tick), 5.0) < 1.0) {
            vec2 combPos = beeFindNearbyCell(b.pos, CELL_WAX_COMB, 8);
            if (combPos.x >= 0.0) {
                // Check that the comb cell is truly empty (low fill)
                vec4 combCell = beeReadHive(combPos);
                if (combCell.g < 0.01) {
                    b.target_x = combPos.x;
                    b.target_y = combPos.y;
                    b.flags = beeSetFlag(b.flags, FLAG_HAS_TARGET);
                }
            }
        }

        // Move toward target comb cell
        if (beeTestFlag(b.flags, FLAG_HAS_TARGET)) {
            vec2 target = vec2(b.target_x, b.target_y);
            b.vel += beeSteer(b.pos, target, b.vel, 0.5);
            float dist = length(target - b.pos);
            if (dist < 1.5) {
                // Lay egg
                ivec2 cellPx = ivec2(floor(target));
                vec4 cell = beeReadHive(target);
                if (beeCellMatch(cell.r, CELL_WAX_COMB) && cell.g < 0.01) {
                    beeWriteHive(cellPx, vec4(CELL_BROOD_EGG, 0.0, cell.b, 0.0));
                }
                b.flags = beeClearFlag(b.flags, FLAG_HAS_TARGET);
            }
        } else {
            // Wander slowly near center
            vec2 center = beeHiveCenter();
            vec2 wTarget = center + beeWander(idx, u_tick) * 5.0;
            b.vel += beeSteer(b.pos, wTarget, b.vel, 0.3);
        }

        // Switch to resting if low energy
        if (b.energy < 0.3) {
            b.state = STATE_STEP1; // resting
        }
    }
    else if (b.state == STATE_STEP1) {
        // Resting: stay still, wait for nurses to feed
        b.vel *= 0.5;
        // Recover energy slowly (nurses deposit food nearby)
        b.energy += 0.0005;
        if (b.energy > 0.6) {
            b.state = STATE_IDLE; // resume laying
        }
    }
    return b;
}

)" R"(

// ── DRONE ───────────────────────────────────────────────────────
// States: 0=eating, 1=wandering

BeeDat beeDroneUpdate(BeeDat b, int idx) {
    b.energy -= 0.0004;

    if (b.state == STATE_IDLE) {
        // Eating: find nearby honey cell and consume
        vec2 honeyPos = beeFindNearbyCell(b.pos, CELL_HONEY, 6);
        if (honeyPos.x >= 0.0) {
            b.vel += beeSteer(b.pos, honeyPos, b.vel, 0.8);
            float dist = length(honeyPos - b.pos);
            if (dist < 1.5) {
                // Consume honey at 2x worker rate
                ivec2 hpx = ivec2(floor(honeyPos));
                vec4 hcell = beeReadHive(honeyPos);
                float newFill = max(hcell.g - 0.02, 0.0);
                beeWriteHive(hpx, vec4(hcell.r, newFill, hcell.b, hcell.a));
                b.energy = min(b.energy + 0.05, 1.0);
                b.state = STATE_STEP1; // wandering after eating
            }
        } else {
            b.state = STATE_STEP1;
        }
    }
    else if (b.state == STATE_STEP1) {
        // Wandering randomly, no useful work
        vec2 wander = beeWander(idx, u_tick);
        b.vel += wander * 0.15;
        // Return to eating periodically
        if (beeHash(vec2(float(idx) * 1.3, float(u_tick) * 0.2)) > 0.95) {
            b.state = STATE_IDLE;
        }
    }
    return b;
}

)" R"(

// ═════════════════════════════════════════════════════════════════
// MAIN — one thread per bee
// ═════════════════════════════════════════════════════════════════

// ── Determine role for a newly spawned bee based on player ratios ──
float beeAssignRole(int idx) {
    float r = beeHash(vec2(float(idx) * 1.73, float(u_tick) * 0.31));

    // Drone production: 10% chance if enabled, spring/summer only
    if (u_drone_production > 0.5 && (u_season == 0 || u_season == 1)) {
        if (r < 0.1) return BEE_ROLE_DRONE;
        r = (r - 0.1) / 0.9; // re-normalize
    }

    // Cumulative role percentages
    float cum = u_forager_pct;
    if (r < cum) return BEE_ROLE_FORAGER;
    cum += u_nurse_pct;
    if (r < cum) return BEE_ROLE_NURSE;
    cum += u_builder_pct;
    if (r < cum) return BEE_ROLE_BUILDER;
    cum += u_guard_pct;
    if (r < cum) return BEE_ROLE_GUARD;
    cum += u_heater_pct;
    if (r < cum) return BEE_ROLE_HEATER;
    return BEE_ROLE_SCOUT;  // remainder
}

void main() {
    int idx = int(gl_GlobalInvocationID.x);
    if (idx >= u_bee_count) return;

    BeeDat b = beeLoad(idx);

    // ── Dead bee slot recycling: spawn new bee from emerged brood ──
    if (!beeTestFlag(b.flags, FLAG_ALIVE)) {
        // Only attempt spawn every few ticks to avoid all dead bees scanning at once
        if (mod(float(u_tick + idx), 7.0) > 1.0) return;

        // Search nearby for a recently-emerged brood cell (wax_comb with age=0)
        // This pairs with the hive update setting age=0 when pupa emerges
        vec2 center = beeHiveCenter();
        vec2 searchPos = center + beeWander(idx, u_tick) * 20.0;
        ivec2 ic = ivec2(floor(searchPos));
        for (int dy = -6; dy <= 6; dy++) {
            for (int dx = -6; dx <= 6; dx++) {
                ivec2 cp = ic + ivec2(dx, dy);
                if (cp.x < 0 || cp.x >= int(HIVE_RES) ||
                    cp.y < 0 || cp.y >= int(HIVE_RES)) continue;
                vec4 c = beeReadHive(vec2(cp));
                // Look for empty comb that was recently a pupa (age very low, hive update just cleared it)
                // We detect this by: wax_comb cell with age < 2.0 near brood area
                if (beeCellMatch(c.r, CELL_WAX_COMB) && c.a < 2.0 && c.g < 0.01) {
                    // Check if surrounded by brood (confirming it was a pupa)
                    bool nearBrood = false;
                    for (int ny = -1; ny <= 1; ny++) {
                        for (int nx = -1; nx <= 1; nx++) {
                            ivec2 np = cp + ivec2(nx, ny);
                            if (np.x < 0 || np.x >= int(HIVE_RES) ||
                                np.y < 0 || np.y >= int(HIVE_RES)) continue;
                            vec4 nc = beeReadHive(vec2(np));
                            if (beeCellMatch(nc.r, CELL_BROOD_EGG) ||
                                beeCellMatch(nc.r, CELL_BROOD_LARVA) ||
                                beeCellMatch(nc.r, CELL_BROOD_PUPA)) {
                                nearBrood = true;
                            }
                        }
                    }
                    if (nearBrood) {
                        // Spawn new bee in this slot
                        b.pos = vec2(cp) + 0.5;
                        b.vel = vec2(0.0);
                        b.role = beeAssignRole(idx);
                        b.state = STATE_IDLE;
                        b.energy = 1.0;
                        b.carried = 0.0;
                        b.target_x = 0.0;
                        b.target_y = 0.0;
                        b.age = 0.0;
                        b.flags = FLAG_ALIVE;
                        // Mark the cell with age > 2 so other dead bees don't also spawn here
                        beeWriteHive(cp, vec4(c.r, c.g, c.b, 10.0));
                        beeStore(idx, b);
                        return;
                    }
                }
            }
        }
        return; // still dead, no spawn opportunity
    }

    // ── Age ─────────────────────────────────────────────────────
    b.age += 1.0;

    // ── Lifespan check ──────────────────────────────────────────
    // Workers live ~2000 ticks, drones ~1000, queen is immortal (unless starved)
    float lifespan = 2000.0;
    if (b.role == BEE_ROLE_DRONE)  lifespan = 1000.0;
    if (b.role == BEE_ROLE_QUEEN)  lifespan = 999999.0;

    // Death: energy depleted or age exceeded
    if (b.energy <= 0.0 || b.age > lifespan) {
        b.flags = beeClearFlag(b.flags, FLAG_ALIVE);
        b.vel = vec2(0.0);
        beeStore(idx, b);
        return;
    }

    // ── Dispatch to role-specific state machine ─────────────────
    float role = b.role;
    if      (role == BEE_ROLE_FORAGER) b = beeForagerUpdate(b, idx);
    else if (role == BEE_ROLE_NURSE)   b = beeNurseUpdate(b, idx);
    else if (role == BEE_ROLE_BUILDER) b = beeBuilderUpdate(b, idx);
    else if (role == BEE_ROLE_GUARD)   b = beeGuardUpdate(b, idx);
    else if (role == BEE_ROLE_HEATER)  b = beeHeaterUpdate(b, idx);
    else if (role == BEE_ROLE_SCOUT)   b = beeScoutUpdate(b, idx);
    else if (role == BEE_ROLE_QUEEN)   b = beeQueenUpdate(b, idx);
    else if (role == BEE_ROLE_DRONE)   b = beeDroneUpdate(b, idx);

    // ── Movement integration ────────────────────────────────────
    // Apply velocity with damping
    b.vel *= 0.95;
    float speed = length(b.vel);
    float maxSpd = 3.0;
    if (speed > maxSpd) {
        b.vel = normalize(b.vel) * maxSpd;
    }
    b.pos += b.vel;

    // ── Clamp to bounds ─────────────────────────────────────────
    // Bees outside hive can go beyond grid; inside bees clamp to grid
    if (!beeTestFlag(b.flags, FLAG_OUTSIDE)) {
        b.pos = clamp(b.pos, vec2(1.0), vec2(HIVE_RES - 2.0));
    } else {
        // Outside bees have a larger range (flower patches up to 500 away)
        b.pos = clamp(b.pos, vec2(-500.0), vec2(HIVE_RES + 500.0));
    }

    beeStore(idx, b);
}
)";
    return s.str();
}

// =====================================================================
// Composite display shader
// =====================================================================

std::string buildBeeCompositeShaderBody() {
    std::ostringstream s;
    s << R"(
layout(local_size_x = 16, local_size_y = 16) in;
layout(rgba32f, binding = 0) uniform image2D outTex;

uniform sampler2D u_hive;          // hive grid texture
uniform int       u_display_mode;  // 0=overview, 1=forager, 2=temperature, 3=resources, 4=stats
uniform ivec2     u_resolution;
uniform int       u_bee_count;
uniform int       u_tick;
uniform float     u_target_temp;

// ── Bee SSBO for dot rendering ──────────────────────────────────
struct BeeDat {
    vec2  pos;
    vec2  vel;
    float role;
    float state;
    float energy;
    float carried;
    float target_x;
    float target_y;
    float age;
    float flags;
};

layout(std430, binding = 0) buffer BeeBuffer {
    vec4 beeData[];
};

// ── Flower patches for forager map ──────────────────────────────
layout(std430, binding = 1) buffer FlowerBuffer {
    vec4 flowerData[];
};

uniform int u_flower_count;

// Phase 3-4 uniforms
uniform int   u_season;
uniform float u_outside_temp;
uniform int   u_is_raining;
uniform int   u_active_event;   // ColonyEvent enum value

// Colony stats uniforms for Mode 4
uniform int   u_population;
uniform float u_honey_reserves;
uniform float u_pollen_reserves;
uniform float u_avg_brood_temp;
uniform int   u_brood_count;
uniform float u_role_counts[8]; // forager, nurse, builder, guard, heater, scout, queen, drone

)" R"(

// ── Load one bee from SSBO ──────────────────────────────────────
BeeDat beeLoadComposite(int idx) {
    BeeDat b;
    int base = idx * 3;
    vec4 v0 = beeData[base + 0];
    vec4 v1 = beeData[base + 1];
    vec4 v2 = beeData[base + 2];
    b.pos      = v0.xy;
    b.vel      = v0.zw;
    b.role     = v1.x;
    b.state    = v1.y;
    b.energy   = v1.z;
    b.carried  = v1.w;
    b.target_x = v2.x;
    b.target_y = v2.y;
    b.age      = v2.z;
    b.flags    = v2.w;
    return b;
}

// ── Role color ──────────────────────────────────────────────────
vec3 beeRoleColor(float role) {
    if (role == BEE_ROLE_FORAGER) return vec3(0.9, 0.2, 0.2);  // red
    if (role == BEE_ROLE_NURSE)   return vec3(0.2, 0.4, 0.9);  // blue
    if (role == BEE_ROLE_BUILDER) return vec3(0.9, 0.9, 0.2);  // yellow
    if (role == BEE_ROLE_GUARD)   return vec3(0.2, 0.8, 0.3);  // green
    if (role == BEE_ROLE_HEATER)  return vec3(1.0, 0.6, 0.1);  // orange
    if (role == BEE_ROLE_SCOUT)   return vec3(0.7, 0.3, 0.9);  // purple
    if (role == BEE_ROLE_QUEEN)   return vec3(1.0, 1.0, 1.0);  // white
    if (role == BEE_ROLE_DRONE)   return vec3(0.5, 0.5, 0.5);  // grey
    return vec3(1.0, 0.0, 1.0); // magenta fallback
}

// ── Cell type color ─────────────────────────────────────────────
vec3 beeCellColor(float cellType, float fill) {
    float brightness = 0.4 + 0.6 * fill;
    if (beeCellMatch(cellType, CELL_HONEY))       return vec3(0.9, 0.75, 0.2) * brightness;
    if (beeCellMatch(cellType, CELL_POLLEN))      return vec3(0.9, 0.6, 0.15) * brightness;
    if (beeCellMatch(cellType, CELL_BROOD_EGG))   return vec3(0.95, 0.92, 0.8) * brightness;
    if (beeCellMatch(cellType, CELL_BROOD_LARVA)) return vec3(0.95, 0.90, 0.75) * brightness;
    if (beeCellMatch(cellType, CELL_BROOD_PUPA))  return vec3(0.88, 0.85, 0.70) * brightness;
    if (beeCellMatch(cellType, CELL_WAX_COMB))    return vec3(0.55, 0.50, 0.40) * brightness;
    if (beeCellMatch(cellType, CELL_WAX_CAP))     return vec3(0.45, 0.40, 0.30) * brightness;
    if (beeCellMatch(cellType, CELL_ROYAL_JELLY)) return vec3(0.85, 0.80, 0.95) * brightness;
    return vec3(0.0); // empty
}

)" R"(

// ── Temperature to tint color ───────────────────────────────────
vec3 beeTempTint(float temp) {
    // blue=cold (<28), neutral=32-35, red=hot (>38)
    if (temp < 28.0) {
        float t = smoothstep(20.0, 28.0, temp);
        return mix(vec3(0.0, 0.0, 0.15), vec3(0.0), t);
    }
    if (temp > 38.0) {
        float t = smoothstep(38.0, 45.0, temp);
        return mix(vec3(0.0), vec3(0.15, 0.0, 0.0), t);
    }
    return vec3(0.0); // neutral range
}

// ── Temperature heatmap color (for Mode 2) ──────────────────────
vec3 beeTempHeatmap(float temp) {
    // blue (<28) -> green (32) -> yellow (35) -> red (>38)
    if (temp < 28.0) return vec3(0.1, 0.2, 0.8);
    if (temp < 32.0) {
        float t = (temp - 28.0) / 4.0;
        return mix(vec3(0.1, 0.2, 0.8), vec3(0.1, 0.8, 0.2), t);
    }
    if (temp < 35.0) {
        float t = (temp - 32.0) / 3.0;
        return mix(vec3(0.1, 0.8, 0.2), vec3(0.9, 0.9, 0.1), t);
    }
    if (temp < 38.0) {
        float t = (temp - 35.0) / 3.0;
        return mix(vec3(0.9, 0.9, 0.1), vec3(0.9, 0.2, 0.1), t);
    }
    return vec3(0.9, 0.1, 0.1);
}

)" R"(

// ═════════════════════════════════════════════════════════════════
// MODE 0: HIVE OVERVIEW
// ═════════════════════════════════════════════════════════════════

vec3 beeRenderHiveOverview(ivec2 px, vec2 uv) {
    // Background: dark brown for empty space
    vec3 col = vec3(0.12, 0.08, 0.05);

    // Read hive cell
    vec4 cell = texture(u_hive, uv);
    float cellType = cell.r;
    float fill     = cell.g;
    float temp     = cell.b;

    // Draw comb cells (anything non-empty)
    if (!beeCellMatch(cellType, CELL_EMPTY)) {
        col = beeCellColor(cellType, fill);
        // Temperature as subtle tint
        col += beeTempTint(temp) * 0.3;
    }

    // Hive entrance at bottom: gap in comb
    float entranceDist = abs(uv.x - 0.5);
    float entranceY = 1.0 - uv.y;
    if (entranceY < 0.03 && entranceDist < 0.08) {
        col = mix(col, vec3(0.06, 0.04, 0.02), 0.7);
    }

    // Render bees as colored dots
    vec2 gridPos = uv * HIVE_RES;
    for (int i = 0; i < u_bee_count; i++) {
        // Early-out: only check up to 5000 bees per pixel for perf
        if (i >= 5000) break;
        BeeDat b = beeLoadComposite(i);
        if (!beeTestFlag(b.flags, FLAG_ALIVE)) continue;
        // Skip bees outside hive for overview
        if (beeTestFlag(b.flags, FLAG_OUTSIDE)) continue;

        float dist = length(b.pos - gridPos);
        float radius = (b.role == BEE_ROLE_QUEEN) ? 3.0 : 2.0;
        if (dist < radius) {
            float alpha = smoothstep(radius, radius * 0.3, dist);
            vec3 beeCol = beeRoleColor(b.role);
            col = mix(col, beeCol, alpha * 0.9);
        }
    }

    return col;
}

)" R"(

// ═════════════════════════════════════════════════════════════════
// MODE 1: FORAGER MAP
// ═════════════════════════════════════════════════════════════════

vec3 beeRenderForagerMap(ivec2 px, vec2 uv) {
    // Zoomed-out view: hive small at center, flower patches around
    // Map covers -500 to 756 (hive at 0-256 range, centered)
    float mapRange = 600.0;
    vec2 worldPos = (uv - 0.5) * mapRange * 2.0 + vec2(HIVE_RES * 0.5);

    vec3 col = vec3(0.15, 0.25, 0.12); // green background (outside)

    // Draw hive as small bright block
    vec2 hiveUV = worldPos / HIVE_RES;
    if (hiveUV.x >= 0.0 && hiveUV.x <= 1.0 && hiveUV.y >= 0.0 && hiveUV.y <= 1.0) {
        vec4 cell = texture(u_hive, hiveUV);
        if (!beeCellMatch(cell.r, CELL_EMPTY)) {
            col = vec3(0.6, 0.5, 0.2); // golden hive
        }
    }

    // Distance rings from hive center
    float distFromCenter = length(worldPos - vec2(HIVE_RES * 0.5));
    for (int ring = 1; ring <= 5; ring++) {
        float ringDist = float(ring) * 100.0;
        if (abs(distFromCenter - ringDist) < 1.5) {
            col = mix(col, vec3(0.3, 0.4, 0.3), 0.5);
        }
    }

    // Draw flower patches as colored circles
    for (int i = 0; i < u_flower_count; i++) {
        int fbase = i * 2;
        vec4 fv0 = flowerData[fbase + 0];
        vec4 fv1 = flowerData[fbase + 1];
        vec2 fpos = fv0.xy;
        float nectar = fv0.z;
        float known = fv1.y;
        float d = length(worldPos - fpos);
        if (d < 12.0) {
            float alpha = smoothstep(12.0, 4.0, d);
            // Bright if known, dim if unknown
            float bright = known >= 1.0 ? 1.0 : 0.3;
            vec3 flowerCol = vec3(0.9, 0.7, 0.2) * bright * (0.3 + 0.7 * nectar);
            col = mix(col, flowerCol, alpha);
        }
    }

    // Draw forager/scout bees as small dots
    for (int i = 0; i < u_bee_count; i++) {
        if (i >= 5000) break;
        BeeDat b = beeLoadComposite(i);
        if (!beeTestFlag(b.flags, FLAG_ALIVE)) continue;
        if (b.role != BEE_ROLE_FORAGER && b.role != BEE_ROLE_SCOUT) continue;

        float d = length(b.pos - worldPos);
        if (d < 4.0) {
            float alpha = smoothstep(4.0, 1.0, d);
            col = mix(col, beeRoleColor(b.role), alpha * 0.8);
        }
    }

    return col;
}

)" R"(

// ═════════════════════════════════════════════════════════════════
// MODE 2: TEMPERATURE MAP
// ═════════════════════════════════════════════════════════════════

vec3 beeRenderTemperatureMap(ivec2 px, vec2 uv) {
    vec4 cell = texture(u_hive, uv);
    float cellType = cell.r;
    float temp     = cell.b;

    // Background for empty cells
    if (beeCellMatch(cellType, CELL_EMPTY)) {
        return vec3(0.05, 0.05, 0.08);
    }

    vec3 col = beeTempHeatmap(temp);

    // Highlight brood cells (they need temperature maintenance)
    bool isBrood = beeCellMatch(cellType, CELL_BROOD_EGG) ||
                   beeCellMatch(cellType, CELL_BROOD_LARVA) ||
                   beeCellMatch(cellType, CELL_BROOD_PUPA);
    if (isBrood) {
        // White outline effect
        col = mix(col, vec3(1.0), 0.15);
    }

    // Show outside temperature at edges
    float edgeDist = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
    if (edgeDist < 0.02) {
        col = mix(col, vec3(0.3, 0.3, 0.5), 0.5);
    }

    // Draw heater bees as bright orange dots
    vec2 gridPos = uv * HIVE_RES;
    for (int i = 0; i < u_bee_count; i++) {
        if (i >= 5000) break;
        BeeDat b = beeLoadComposite(i);
        if (!beeTestFlag(b.flags, FLAG_ALIVE)) continue;
        if (b.role != BEE_ROLE_HEATER) continue;

        float d = length(b.pos - gridPos);
        if (d < 3.0) {
            float alpha = smoothstep(3.0, 0.5, d);
            col = mix(col, vec3(1.0, 0.6, 0.1), alpha * 0.9);
        }
    }

    return col;
}

)" R"(

// ═════════════════════════════════════════════════════════════════
// MODE 3: RESOURCE MAP
// ═════════════════════════════════════════════════════════════════

vec3 beeRenderResourceMap(ivec2 px, vec2 uv) {
    vec4 cell = texture(u_hive, uv);
    float cellType = cell.r;
    float fill     = cell.g;

    // Dark background for non-storage cells
    vec3 col = vec3(0.05, 0.04, 0.03);

    // Honey cells: gold intensity by fill level
    if (beeCellMatch(cellType, CELL_HONEY)) {
        col = vec3(0.9, 0.75, 0.15) * (0.2 + 0.8 * fill);
    }
    // Pollen cells: orange intensity
    else if (beeCellMatch(cellType, CELL_POLLEN)) {
        col = vec3(0.9, 0.55, 0.1) * (0.2 + 0.8 * fill);
    }
    // Brood: white circles
    else if (beeCellMatch(cellType, CELL_BROOD_EGG) ||
             beeCellMatch(cellType, CELL_BROOD_LARVA) ||
             beeCellMatch(cellType, CELL_BROOD_PUPA)) {
        col = vec3(0.8, 0.8, 0.85) * (0.3 + 0.7 * fill);
    }
    // Empty comb: very dark
    else if (beeCellMatch(cellType, CELL_WAX_COMB)) {
        col = vec3(0.15, 0.12, 0.08);
    }

    return col;
}

)" R"(

// ═════════════════════════════════════════════════════════════════
// MODE 4: COLONY STATS VISUALIZATION
// ═════════════════════════════════════════════════════════════════

// Helper: draw a filled rectangle
bool beeInRect(vec2 uv, vec2 tl, vec2 br) {
    return uv.x >= tl.x && uv.x <= br.x && uv.y >= tl.y && uv.y <= br.y;
}

vec3 beeRenderColonyStats(ivec2 px, vec2 uv) {
    vec3 col = vec3(0.06, 0.06, 0.08);

    // ── Section 1: Role distribution bars (top 40%) ──
    // Horizontal bars showing % of population per role
    float pop = max(float(u_population), 1.0);
    float topY = 0.02;
    float barHeight = 0.04;
    float barGap = 0.005;
    float labelX = 0.02;
    float barStartX = 0.12;
    float barMaxW = 0.85;

    // 7 roles: forager(0), nurse(1), builder(2), guard(3), heater(4), scout(5), drone(7=index 7)
    int roleIndices[7];
    roleIndices[0] = 0; roleIndices[1] = 1; roleIndices[2] = 2;
    roleIndices[3] = 3; roleIndices[4] = 4; roleIndices[5] = 5;
    roleIndices[6] = 7;

    for (int i = 0; i < 7; i++) {
        float yTop = topY + float(i) * (barHeight + barGap);
        float yBot = yTop + barHeight;
        float pct = u_role_counts[roleIndices[i]] / pop;
        float barW = barStartX + pct * barMaxW;

        if (uv.y >= yTop && uv.y <= yBot) {
            // Background bar (dark)
            if (uv.x >= barStartX && uv.x <= barStartX + barMaxW) {
                col = vec3(0.12, 0.12, 0.15);
            }
            // Filled bar
            if (uv.x >= barStartX && uv.x <= barW) {
                int ri = roleIndices[i];
                col = beeRoleColor(float(ri)) * 0.85;
                // Brighter edge
                float edge = smoothstep(0.0, 0.003, uv.y - yTop) *
                             smoothstep(0.0, 0.003, yBot - uv.y);
                col *= (0.7 + 0.3 * edge);
            }
            // Label area
            if (uv.x >= labelX && uv.x < barStartX - 0.01) {
                col = vec3(0.15, 0.15, 0.18);
            }
        }
    }

    // ── Section 2: Resource meters (middle) ──
    float meterY = 0.36;
    float meterH = 0.06;
    float meterGap = 0.02;

    // Honey meter (gold)
    float honeyPct = clamp(u_honey_reserves / max(pop * 0.5, 10.0), 0.0, 1.0);
    if (beeInRect(uv, vec2(0.05, meterY), vec2(0.95, meterY + meterH))) {
        col = vec3(0.12, 0.10, 0.05); // bg
        if (uv.x < 0.05 + honeyPct * 0.90) {
            float t = (uv.x - 0.05) / 0.90;
            col = mix(vec3(0.7, 0.5, 0.1), vec3(0.95, 0.8, 0.2), t) * 0.9;
        }
    }

    // Pollen meter (orange)
    float pollenPct = clamp(u_pollen_reserves / max(pop * 0.3, 5.0), 0.0, 1.0);
    float pollenY = meterY + meterH + meterGap;
    if (beeInRect(uv, vec2(0.05, pollenY), vec2(0.95, pollenY + meterH))) {
        col = vec3(0.10, 0.08, 0.04);
        if (uv.x < 0.05 + pollenPct * 0.90) {
            col = vec3(0.9, 0.55, 0.1) * 0.85;
        }
    }

    // ── Section 3: Temperature gauge (brood temp vs target) ──
    float tempY = pollenY + meterH + meterGap * 2.0;
    float tempH = 0.06;
    if (beeInRect(uv, vec2(0.05, tempY), vec2(0.95, tempY + tempH))) {
        // Temperature bar: blue (cold) -> green (ok) -> yellow (target) -> red (hot)
        float t = (uv.x - 0.05) / 0.90;
        float tempRange = 20.0 + t * 25.0; // 20-45 C range
        col = beeTempHeatmap(tempRange) * 0.4;

        // Current average brood temperature marker
        float avgT = clamp((u_avg_brood_temp - 20.0) / 25.0, 0.0, 1.0);
        float markerX = 0.05 + avgT * 0.90;
        if (abs(uv.x - markerX) < 0.005) {
            col = vec3(1.0); // white marker for current temp
        }

        // Target temperature marker
        float targetT = clamp((u_target_temp - 20.0) / 25.0, 0.0, 1.0);
        float targetX = 0.05 + targetT * 0.90;
        if (abs(uv.x - targetX) < 0.003) {
            col = vec3(0.0, 1.0, 0.0); // green marker for target
        }
    }

    // ── Section 4: Season indicator ──
    float seasonY = tempY + tempH + meterGap * 2.0;
    float seasonH = 0.05;
    if (beeInRect(uv, vec2(0.05, seasonY), vec2(0.95, seasonY + seasonH))) {
        // 4 colored blocks for seasons, highlight current
        float sx = (uv.x - 0.05) / 0.90;
        int seasonBlock = int(floor(sx * 4.0));
        seasonBlock = clamp(seasonBlock, 0, 3);

        // Season colors: spring=green, summer=yellow, autumn=orange, winter=blue
        vec3 seasonColors[4];
        seasonColors[0] = vec3(0.3, 0.8, 0.3);  // spring
        seasonColors[1] = vec3(0.9, 0.9, 0.2);  // summer
        seasonColors[2] = vec3(0.9, 0.5, 0.15); // autumn
        seasonColors[3] = vec3(0.3, 0.4, 0.9);  // winter

        col = seasonColors[seasonBlock] * 0.3;
        if (seasonBlock == u_season) {
            col = seasonColors[seasonBlock] * 0.9; // bright for current
        }

        // Rain indicator: blue tint
        if (u_is_raining > 0 && seasonBlock == u_season) {
            col = mix(col, vec3(0.2, 0.3, 0.8), 0.4);
        }
    }

    // ── Section 5: Event warnings ──
    float eventY = seasonY + seasonH + meterGap * 2.0;
    float eventH = 0.05;
    if (u_active_event > 0) {
        if (beeInRect(uv, vec2(0.05, eventY), vec2(0.95, eventY + eventH))) {
            // Pulsing warning color
            float pulse = 0.6 + 0.4 * sin(float(u_tick) * 0.2);
            vec3 eventCol = vec3(1.0, 0.4, 0.1); // orange default
            if (u_active_event == 4) eventCol = vec3(1.0, 0.15, 0.15); // varroa = red
            if (u_active_event == 3) eventCol = vec3(1.0, 1.0, 0.2);   // swarming = yellow
            if (u_active_event == 5) eventCol = vec3(0.8, 0.3, 0.1);   // robbing = dark orange
            col = eventCol * pulse * 0.8;
        }
    }

    // ── Section 6: Brood and population numbers (bottom area) ──
    float infoY = eventY + eventH + meterGap * 2.0;
    float infoH = 0.12;
    if (beeInRect(uv, vec2(0.05, infoY), vec2(0.95, infoY + infoH))) {
        // Population dot visualization: one dot per ~50 bees
        float dotArea = (uv.x - 0.05) * (infoY + infoH - uv.y);
        int dotIdx = int(dotArea * 2000.0);
        float dotCount = float(u_population) / 50.0;
        if (float(dotIdx) < dotCount) {
            float h = beeHash(vec2(float(dotIdx) * 1.3, 7.7));
            col = beeRoleColor(floor(h * 6.0)) * 0.6;
        } else {
            col = vec3(0.08, 0.08, 0.10);
        }

        // Brood count: small white dots in right portion
        if (uv.x > 0.7) {
            float broodArea = (uv.x - 0.7) * (infoY + infoH - uv.y);
            int broodDot = int(broodArea * 5000.0);
            if (float(broodDot) < float(u_brood_count) / 10.0) {
                col = vec3(0.9, 0.85, 0.7) * 0.7;
            }
        }
    }

    return col;
}

)" R"(

// ═════════════════════════════════════════════════════════════════
// MAIN
// ═════════════════════════════════════════════════════════════════

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_resolution.x || px.y >= u_resolution.y) return;

    vec2 uv = (vec2(px) + 0.5) / vec2(u_resolution);

    vec3 col = vec3(0.0);

    if (u_display_mode == 0) {
        col = beeRenderHiveOverview(px, uv);
    } else if (u_display_mode == 1) {
        col = beeRenderForagerMap(px, uv);
    } else if (u_display_mode == 2) {
        col = beeRenderTemperatureMap(px, uv);
    } else if (u_display_mode == 3) {
        col = beeRenderResourceMap(px, uv);
    } else {
        col = beeRenderColonyStats(px, uv);
    }

    imageStore(outTex, px, vec4(col, 1.0));
}
)";
    return s.str();
}
