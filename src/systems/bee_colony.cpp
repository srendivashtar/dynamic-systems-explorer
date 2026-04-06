#include "bee_colony.h"
#include <imgui.h>
#include <implot.h>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <random>

// ── Helper: compile a single compute shader source into a linked program ──

static GLuint compileComputeShader(const std::string& src, std::string& error) {
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    const char* c = src.c_str();
    glShaderSource(shader, 1, &c, nullptr);
    glCompileShader(shader);

    int ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetShaderInfoLog(shader, sizeof(buf), nullptr, buf);
        error = std::string("Compile: ") + buf;
        std::cerr << "[BeeColony] GLSL error:\n" << buf << "\n--- Source ---\n" << src << "\n";
        glDeleteShader(shader);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, shader);
    glLinkProgram(prog);
    glDeleteShader(shader);

    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetProgramInfoLog(prog, sizeof(buf), nullptr, buf);
        error = std::string("Link: ") + buf;
        std::cerr << "[BeeColony] Link error:\n" << buf << "\n";
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

// ── Season names ────────────────────────────────────────────────

static const char* SEASON_NAMES[] = {"Spring", "Summer", "Autumn", "Winter"};

// ── Role names ──────────────────────────────────────────────────

static const char* ROLE_NAMES[] = {
    "Forager", "Nurse", "Builder", "Guard", "Heater", "Scout", "Queen", "Drone", "Larva"
};

// ── Role colors (ImVec4 for UI) ─────────────────────────────────

static const ImVec4 ROLE_COLORS[] = {
    {1.0f, 0.3f, 0.3f, 1.0f},   // Forager — red
    {0.3f, 0.5f, 1.0f, 1.0f},   // Nurse — blue
    {1.0f, 1.0f, 0.3f, 1.0f},   // Builder — yellow
    {0.3f, 1.0f, 0.3f, 1.0f},   // Guard — green
    {1.0f, 0.6f, 0.2f, 1.0f},   // Heater — orange
    {0.7f, 0.3f, 1.0f, 1.0f},   // Scout — purple
    {1.0f, 1.0f, 1.0f, 1.0f},   // Queen — white
    {0.5f, 0.5f, 0.5f, 1.0f},   // Drone — grey
    {0.8f, 0.8f, 0.6f, 1.0f},   // Larva — cream
};

// ── Constructor / Destructor ────────────────────────────────────

BeeColony::BeeColony() {
    m_hiveDirty = true;
    rebuildParams();
}

BeeColony::~BeeColony() {
    freeTextures();
    if (m_beeSSBO)            glDeleteBuffers(1, &m_beeSSBO);
    if (m_flowerUBO)          glDeleteBuffers(1, &m_flowerUBO);
    if (m_hiveUpdateProgram)  glDeleteProgram(m_hiveUpdateProgram);
    if (m_beeBehaviourProgram) glDeleteProgram(m_beeBehaviourProgram);
    if (m_compositeProgram)   glDeleteProgram(m_compositeProgram);
    if (m_displayTex)         glDeleteTextures(1, &m_displayTex);
}

// ── Texture management ──────────────────────────────────────────

void BeeColony::allocateTextures() {
    freeTextures();

    // Hive grid textures (ping-pong pair, 256x256 RGBA32F)
    std::vector<float> zeros(HIVE_SIZE * HIVE_SIZE * 4, 0.0f);
    for (int i = 0; i < 2; i++) {
        if (!m_hiveTex[i]) {
            glGenTextures(1, &m_hiveTex[i]);
        }
        glBindTexture(GL_TEXTURE_2D, m_hiveTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, HIVE_SIZE, HIVE_SIZE, 0,
                     GL_RGBA, GL_FLOAT, zeros.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    m_hiveCurrent = 0;

    // Bee SSBO (50K x 48 bytes = 2.4 MB)
    if (!m_beeSSBO) {
        glGenBuffers(1, &m_beeSSBO);
    }
    std::vector<float> beeZeros(MAX_BEES * 12, 0.0f);  // 48 bytes = 12 floats per bee
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_beeSSBO);
    glBufferData(GL_SHADER_STORAGE_BUFFER, MAX_BEES * 48, beeZeros.data(), GL_DYNAMIC_DRAW);

    // Flower SSBO (max 20 patches, 32 bytes each = 8 floats = 2 vec4s)
    if (!m_flowerUBO) {
        glGenBuffers(1, &m_flowerUBO);
    }
    std::vector<float> flowerZeros(MAX_FLOWERS * 8, 0.0f);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_flowerUBO);
    glBufferData(GL_SHADER_STORAGE_BUFFER, MAX_FLOWERS * 8 * sizeof(float),
                 flowerZeros.data(), GL_DYNAMIC_DRAW);
}

void BeeColony::freeTextures() {
    for (int i = 0; i < 2; i++) {
        if (m_hiveTex[i]) {
            glDeleteTextures(1, &m_hiveTex[i]);
            m_hiveTex[i] = 0;
        }
    }
}

// ── Parameters ──────────────────────────────────────────────────

void BeeColony::rebuildParams() {
    m_params.clear();
    m_params.push_back({"forager_pct", 0, 100, 40, (double)m_foragerPct,
        "Percentage of new adult bees that become foragers. Foragers collect nectar from flowers."});
    m_params.push_back({"nurse_pct", 0, 100, 25, (double)m_nursePct,
        "Percentage of new adults that become nurses. Nurses feed brood and the queen."});
    m_params.push_back({"builder_pct", 0, 100, 10, (double)m_builderPct,
        "Percentage of new adults that become builders. Builders construct new wax comb cells."});
    m_params.push_back({"guard_pct", 0, 100, 10, (double)m_guardPct,
        "Percentage of new adults that become guards. Guards patrol the hive entrance."});
    m_params.push_back({"heater_pct", 0, 100, 10, (double)m_heaterPct,
        "Percentage of new adults that become heaters. Heaters maintain brood temperature."});
    m_params.push_back({"scout_pct", 0, 100, 5, (double)m_scoutPct,
        "Percentage of new adults that become scouts. Scouts explore for new flower patches."});
    m_params.push_back({"target_temp", 30, 38, 35, (double)m_targetTemp,
        "Target temperature (C) for the brood area. Heater bees work to maintain this."});
    m_params.push_back({"forager_range", 50, 500, 200, (double)m_foragerRange,
        "Maximum distance foragers will fly from the hive to collect nectar."});
    m_params.push_back({"guard_aggression", 0.0, 1.0, 0.5, (double)m_guardAggression,
        "How quickly guards engage threats. Higher = faster response but more energy use."});
    m_params.push_back({"drone_production", 0, 1, 0, (double)m_droneProduction,
        "Allow drone production (0=off, 1=on). Drones consume honey but are needed for mating."});
    m_params.push_back({"ticks_per_frame", 1, 50, 5, (double)m_ticksPerFrame,
        "Simulation speed. Each tick = ~1 minute of simulated time. 4000 ticks = 1 year."});
}

void BeeColony::setParam(const std::string& name, double value) {
    for (auto& p : m_params) {
        if (p.name == name) { p.value = value; break; }
    }

    if      (name == "forager_pct")      { m_foragerPct      = (float)value; }
    else if (name == "nurse_pct")        { m_nursePct        = (float)value; }
    else if (name == "builder_pct")      { m_builderPct      = (float)value; }
    else if (name == "guard_pct")        { m_guardPct        = (float)value; }
    else if (name == "heater_pct")       { m_heaterPct       = (float)value; }
    else if (name == "scout_pct")        { m_scoutPct        = (float)value; }
    else if (name == "target_temp")      { m_targetTemp      = (float)value; }
    else if (name == "forager_range")    { m_foragerRange    = (float)value; }
    else if (name == "guard_aggression") { m_guardAggression = (float)value; }
    else if (name == "drone_production") { m_droneProduction = (float)value; }
    else if (name == "ticks_per_frame")  { m_ticksPerFrame   = (int)value; }
}

void BeeColony::reset() {
    m_tick = 0;
    m_season = 0;
    m_playing = false;
    m_hiveDirty = true;
    m_lastError.clear();
    m_activeBees = 0;
    m_stats = {};
    m_flowers.clear();
    m_zoom = 1.0;
    m_centerX = 0.5;
    m_centerY = 0.5;

    // Reset seasonal/event state
    m_outsideTemp = 20.0f;
    m_seasonFactor = 1.0f;
    m_isRaining = false;
    m_rainTicksLeft = 0;
    m_activeEvent = ColonyEvent::None;
    m_eventTicksLeft = 0;
    m_lastWaspTick = 0;
    m_lastBearTick = 0;
    m_lastVarroaTick = 0;
    m_varroaActive = false;
    m_varroaTicksLeft = 0;

    // Re-zero hive textures
    if (m_hiveTex[0]) {
        std::vector<float> zeros(HIVE_SIZE * HIVE_SIZE * 4, 0.0f);
        for (int i = 0; i < 2; i++) {
            if (m_hiveTex[i]) {
                glBindTexture(GL_TEXTURE_2D, m_hiveTex[i]);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, HIVE_SIZE, HIVE_SIZE,
                                GL_RGBA, GL_FLOAT, zeros.data());
            }
        }
    }

    // Re-zero bee SSBO
    if (m_beeSSBO) {
        std::vector<float> beeZeros(MAX_BEES * 12, 0.0f);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_beeSSBO);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, MAX_BEES * 48, beeZeros.data());
    }
}

// ── step() — not used, simulation runs in dispatchCompute ───────

void BeeColony::step(double) {
    // Not used — simulation runs in dispatchCompute
}

// ── Hive initialization ─────────────────────────────────────────

void BeeColony::initHive() {
    // Build initial hive state on CPU and upload to texture
    std::vector<float> hiveData(HIVE_SIZE * HIVE_SIZE * 4, 0.0f);

    int cx = HIVE_SIZE / 2;  // center of grid = 128
    int cy = HIVE_SIZE / 2;

    // Fill center 50x50 with wax_comb (type=0.1)
    int combHalf = 25;
    for (int y = cy - combHalf; y < cy + combHalf; y++) {
        for (int x = cx - combHalf; x < cx + combHalf; x++) {
            if (x < 0 || x >= HIVE_SIZE || y < 0 || y >= HIVE_SIZE) continue;
            int idx = (y * HIVE_SIZE + x) * 4;
            hiveData[idx + 0] = 0.1f;   // R = cell type: wax_comb
            hiveData[idx + 1] = 0.0f;   // G = fill level
            hiveData[idx + 2] = 25.0f;  // B = temperature (ambient)
            hiveData[idx + 3] = 0.0f;   // A = age
        }
    }

    // Place honey (type=0.2, fill=0.5) in a ring around the center
    // Inner ring: distance 15-24 from center
    for (int y = cy - combHalf; y < cy + combHalf; y++) {
        for (int x = cx - combHalf; x < cx + combHalf; x++) {
            if (x < 0 || x >= HIVE_SIZE || y < 0 || y >= HIVE_SIZE) continue;
            float dx = (float)(x - cx);
            float dy = (float)(y - cy);
            float dist = std::sqrt(dx * dx + dy * dy);
            if (dist >= 15.0f && dist < 24.0f) {
                int idx = (y * HIVE_SIZE + x) * 4;
                hiveData[idx + 0] = 0.2f;   // honey
                hiveData[idx + 1] = 0.5f;   // fill level
                hiveData[idx + 2] = 28.0f;  // temperature
                hiveData[idx + 3] = 0.0f;   // age
            }
        }
    }

    // Place brood (type=0.6) in center area (distance < 10 from center)
    // Set initial temperature to 33 C in brood area
    for (int y = cy - 10; y <= cy + 10; y++) {
        for (int x = cx - 10; x <= cx + 10; x++) {
            if (x < 0 || x >= HIVE_SIZE || y < 0 || y >= HIVE_SIZE) continue;
            float dx = (float)(x - cx);
            float dy = (float)(y - cy);
            float dist = std::sqrt(dx * dx + dy * dy);
            if (dist < 10.0f) {
                int idx = (y * HIVE_SIZE + x) * 4;
                hiveData[idx + 0] = 0.6f;    // brood_egg
                hiveData[idx + 1] = 0.0f;    // development stage 0
                hiveData[idx + 2] = 33.0f;   // brood temperature
                hiveData[idx + 3] = 0.0f;    // age
            }
        }
    }

    // Upload to both ping-pong textures
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, m_hiveTex[i]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, HIVE_SIZE, HIVE_SIZE,
                        GL_RGBA, GL_FLOAT, hiveData.data());
    }
}

// ── Bee spawning ────────────────────────────────────────────────

void BeeColony::spawnBees() {
    // Starting colony: 500 bees + 1 queen
    // Position: random within hive comb area (center 50x50)

    int cx = HIVE_SIZE / 2;
    int cy = HIVE_SIZE / 2;
    int combHalf = 25;

    std::mt19937 rng(42);
    std::uniform_real_distribution<float> combDist(-25.0f, 25.0f);

    // Each bee = 12 floats (48 bytes):
    // [0] pos.x  [1] pos.y  [2] vel.x  [3] vel.y
    // [4] role   [5] state  [6] energy  [7] carried
    // [8] target_x [9] target_y [10] age [11] flags

    std::vector<float> beeData(MAX_BEES * 12, 0.0f);
    int beeIdx = 0;

    // Spawn queen first (role=6)
    {
        float* b = &beeData[beeIdx * 12];
        b[0] = (float)cx;           // pos.x
        b[1] = (float)cy;           // pos.y
        b[2] = 0.0f;                // vel.x
        b[3] = 0.0f;                // vel.y
        b[4] = 6.0f;                // role = queen
        b[5] = 0.0f;                // state = laying
        b[6] = 1.0f;                // energy = full
        b[7] = 0.0f;                // carried
        b[8] = 0.0f;                // target_x
        b[9] = 0.0f;                // target_y
        b[10] = 0.0f;               // age
        b[11] = 4.0f;               // flags: alive (bit2 = 1 => value 4)
        beeIdx++;
    }

    // Spawn 500 worker bees with roles based on default percentages
    // Roles: 0=forager, 1=nurse, 2=builder, 3=guard, 4=heater, 5=scout
    float totalPct = m_foragerPct + m_nursePct + m_builderPct +
                     m_guardPct + m_heaterPct + m_scoutPct;
    if (totalPct < 0.001f) totalPct = 100.0f;

    float cumulative[6];
    cumulative[0] = m_foragerPct / totalPct;
    cumulative[1] = cumulative[0] + m_nursePct / totalPct;
    cumulative[2] = cumulative[1] + m_builderPct / totalPct;
    cumulative[3] = cumulative[2] + m_guardPct / totalPct;
    cumulative[4] = cumulative[3] + m_heaterPct / totalPct;
    cumulative[5] = 1.0f; // scout gets remainder

    std::uniform_real_distribution<float> roleDist(0.0f, 1.0f);

    int startCount = 500;
    for (int i = 0; i < startCount; i++) {
        float px = (float)cx + combDist(rng);
        float py = (float)cy + combDist(rng);
        // Clamp to valid grid range
        px = std::max(0.5f, std::min((float)(HIVE_SIZE - 1) - 0.5f, px));
        py = std::max(0.5f, std::min((float)(HIVE_SIZE - 1) - 0.5f, py));

        // Determine role
        float r = roleDist(rng);
        int role = 5; // default = scout
        for (int j = 0; j < 6; j++) {
            if (r < cumulative[j]) { role = j; break; }
        }

        float* b = &beeData[beeIdx * 12];
        b[0] = px;
        b[1] = py;
        b[2] = 0.0f;   // vel.x
        b[3] = 0.0f;   // vel.y
        b[4] = (float)role;
        b[5] = 0.0f;   // state = idle
        b[6] = 1.0f;   // energy = full
        b[7] = 0.0f;   // carried = 0
        b[8] = 0.0f;   // target_x
        b[9] = 0.0f;   // target_y
        b[10] = 0.0f;  // age = 0
        b[11] = 4.0f;  // flags: alive
        beeIdx++;
    }

    m_activeBees = beeIdx;

    // Upload to SSBO
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_beeSSBO);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, MAX_BEES * 48, beeData.data());
}

// ── Flower patch generation ─────────────────────────────────────

void BeeColony::updateFlowers() {
    // Generate 8-15 flower patches at random positions
    m_flowers.clear();

    std::mt19937 rng(m_tick + 12345);
    std::uniform_int_distribution<int> countDist(8, 15);
    std::uniform_real_distribution<float> angleDist(0.0f, 2.0f * 3.14159265f);
    std::uniform_real_distribution<float> distDist(80.0f, 400.0f);
    std::uniform_real_distribution<float> nectarDist(0.5f, 1.0f);

    int count = countDist(rng);
    float center = HIVE_SIZE / 2.0f;

    for (int i = 0; i < count; i++) {
        FlowerPatch patch;
        float angle = angleDist(rng);
        float dist = distDist(rng);
        patch.pos = glm::vec2(center + dist * std::cos(angle),
                              center + dist * std::sin(angle));
        patch.nectar = nectarDist(rng);
        patch.pollen = nectarDist(rng);
        patch.quality = nectarDist(rng);
        // First 3 patches are known (discovered by initial scouts)
        patch.known = (i < 3) ? 1 : 0;
        m_flowers.push_back(patch);
    }

    uploadFlowerData();
}

// ── Upload flower data to GPU SSBO ─────────────────────────────

void BeeColony::uploadFlowerData() {
    // Each patch: pos.x, pos.y, nectar, pollen, quality, known, pad, pad (8 floats = 2 vec4s)
    std::vector<float> flowerData(MAX_FLOWERS * 8, 0.0f);
    for (int i = 0; i < std::min((int)m_flowers.size(), MAX_FLOWERS); i++) {
        flowerData[i * 8 + 0] = m_flowers[i].pos.x;
        flowerData[i * 8 + 1] = m_flowers[i].pos.y;
        flowerData[i * 8 + 2] = m_flowers[i].nectar;
        flowerData[i * 8 + 3] = m_flowers[i].pollen;
        flowerData[i * 8 + 4] = m_flowers[i].quality;
        flowerData[i * 8 + 5] = (float)m_flowers[i].known;
        flowerData[i * 8 + 6] = 0.0f;
        flowerData[i * 8 + 7] = 0.0f;
    }

    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_flowerUBO);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, MAX_FLOWERS * 8 * sizeof(float),
                    flowerData.data());
}

// ── Per-tick flower regrowth + seasonal nectar ─────────────────

void BeeColony::updateFlowerTick() {
    // Seasonal factor: spring=1.0, summer=1.0, autumn=0.3, winter=0.0
    static const float SEASON_FACTORS[] = {1.0f, 1.0f, 0.3f, 0.0f};
    m_seasonFactor = SEASON_FACTORS[m_season];

    for (auto& f : m_flowers) {
        // Slow nectar regrowth (capped at quality * seasonFactor)
        float maxNectar = f.quality * m_seasonFactor;
        if (f.nectar < maxNectar) {
            f.nectar = std::min(f.nectar + 0.001f, maxNectar);
        } else {
            // Decay toward seasonal max if above it (season change)
            f.nectar = std::max(f.nectar - 0.002f, maxNectar);
        }
        // Pollen follows same pattern
        float maxPollen = f.quality * m_seasonFactor;
        if (f.pollen < maxPollen) {
            f.pollen = std::min(f.pollen + 0.001f, maxPollen);
        } else {
            f.pollen = std::max(f.pollen - 0.002f, maxPollen);
        }
    }

    // Upload updated flower data every 10 ticks (not every tick for perf)
    if (m_tick % 10 == 0) {
        uploadFlowerData();
    }
}

// ── Seasonal weather update ────────────────────────────────────

void BeeColony::updateSeason() {
    m_season = (m_tick / 1000) % 4;

    // Outside temperature: 20 + 10*sin(2*pi*tick/4000)
    m_outsideTemp = 20.0f + 10.0f * std::sin(2.0f * 3.14159265f * m_tick / 4000.0f);

    // Rain: random 50-tick periods during spring/autumn
    if (m_rainTicksLeft > 0) {
        m_rainTicksLeft--;
        m_isRaining = true;
        if (m_rainTicksLeft == 0) m_isRaining = false;
    } else if (m_season == 0 || m_season == 2) {
        // ~1% chance per tick to start rain during spring/autumn
        std::mt19937 rng(m_tick * 7919 + 31337);
        std::uniform_real_distribution<float> chance(0.0f, 1.0f);
        if (chance(rng) < 0.01f) {
            m_rainTicksLeft = 50;
            m_isRaining = true;
        }
    } else {
        m_isRaining = false;
    }
}

// ── Predator attacks ───────────────────────────────────────────

void BeeColony::updatePredators() {
    std::mt19937 rng(m_tick * 6271 + 42);
    std::uniform_real_distribution<float> chance(0.0f, 1.0f);

    // Wasp attack: every ~500 ticks
    if (m_tick - m_lastWaspTick >= 500 && chance(rng) < 0.05f) {
        m_lastWaspTick = m_tick;

        if (m_stats.guardCount < 5) {
            // Wasps steal honey: reduce honey reserves via hive readback+modify
            // Simplified: mark as event, actual honey reduction done in stats update
            m_activeEvent = ColonyEvent::WaspAttack;
            m_eventTicksLeft = 20;

            // Read back hive and reduce some honey cells
            if (m_hiveTex[0]) {
                std::vector<float> hiveData(HIVE_SIZE * HIVE_SIZE * 4);
                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, hiveData.data());

                int stolen = 0;
                for (int i = 0; i < HIVE_SIZE * HIVE_SIZE && stolen < 5; i++) {
                    float type = hiveData[i * 4 + 0];
                    float fill = hiveData[i * 4 + 1];
                    if (std::abs(type - 0.2f) < 0.05f && fill > 0.3f) {
                        hiveData[i * 4 + 1] = std::max(fill - 0.3f, 0.0f);
                        stolen++;
                    }
                }

                if (stolen > 0) {
                    glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, HIVE_SIZE, HIVE_SIZE,
                                    GL_RGBA, GL_FLOAT, hiveData.data());
                }
            }
        } else if (m_stats.guardCount >= 5 && m_stats.guardCount <= 10) {
            // Partial defense: some honey stolen
            m_activeEvent = ColonyEvent::WaspAttack;
            m_eventTicksLeft = 10;
        }
        // If guards > 10, wasps driven off — no effect
    }

    // Bear attack: every ~2000 ticks
    if (m_tick - m_lastBearTick >= 2000 && chance(rng) < 0.02f) {
        m_lastBearTick = m_tick;

        if (m_stats.guardCount < 30) {
            m_activeEvent = ColonyEvent::BearAttack;
            m_eventTicksLeft = 30;

            // Destroy 5-20 edge comb cells
            if (m_hiveTex[0]) {
                std::vector<float> hiveData(HIVE_SIZE * HIVE_SIZE * 4);
                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, hiveData.data());

                int destroyed = 0;
                int maxDestroy = 5 + (30 - std::min(m_stats.guardCount, 30)) / 2;
                maxDestroy = std::min(maxDestroy, 20);

                // Destroy edge cells (within 30 cells of grid boundary)
                for (int y = 0; y < HIVE_SIZE && destroyed < maxDestroy; y++) {
                    for (int x = 0; x < HIVE_SIZE && destroyed < maxDestroy; x++) {
                        int edgeDist = std::min({x, y, HIVE_SIZE - 1 - x, HIVE_SIZE - 1 - y});
                        if (edgeDist > 30) continue;
                        int idx = (y * HIVE_SIZE + x) * 4;
                        float type = hiveData[idx + 0];
                        if (type > 0.05f && std::abs(type - 0.0f) > 0.05f) {
                            hiveData[idx + 0] = 0.0f; // empty
                            hiveData[idx + 1] = 0.0f;
                            hiveData[idx + 3] = 0.0f;
                            destroyed++;
                        }
                    }
                }

                if (destroyed > 0) {
                    glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, HIVE_SIZE, HIVE_SIZE,
                                    GL_RGBA, GL_FLOAT, hiveData.data());
                }
            }
        }
        // If guards >= 30, bear driven off — no effect
    }

    // Event timeout
    if (m_eventTicksLeft > 0) {
        m_eventTicksLeft--;
        if (m_eventTicksLeft == 0 && m_activeEvent != ColonyEvent::VarroaMite
                                  && m_activeEvent != ColonyEvent::Robbing) {
            m_activeEvent = ColonyEvent::None;
        }
    }
}

// ── Colony events: swarming, varroa, robbing ───────────────────

void BeeColony::updateEvents() {
    std::mt19937 rng(m_tick * 3571 + 9973);
    std::uniform_real_distribution<float> chance(0.0f, 1.0f);

    // Swarming: population > 5000 AND honey > 60% capacity
    if (m_stats.totalPopulation > 5000 && m_stats.honeyCapacity > 0.0f) {
        float honeyPct = m_stats.honeyReserves / std::max(m_stats.honeyCapacity, 1.0f);
        if (honeyPct > 0.6f) {
            m_activeEvent = ColonyEvent::Swarming;
            m_eventTicksLeft = 50;

            // Half the bees "leave" (mark as dead by zeroing energy)
            if (m_beeSSBO && m_activeBees > 0) {
                std::vector<float> beeData(m_activeBees * 12);
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_beeSSBO);
                glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                                   m_activeBees * 48, beeData.data());

                int killed = 0;
                int target = m_stats.totalPopulation / 2;
                for (int i = 1; i < m_activeBees && killed < target; i++) {
                    float* b = &beeData[i * 12];
                    int flagsInt = (int)b[11];
                    bool alive = (flagsInt & 4) != 0;
                    int role = (int)b[4];
                    if (alive && role != 6) { // don't kill queen
                        b[6] = 0.0f;  // energy = 0
                        b[11] = (float)(flagsInt & ~4); // clear alive flag
                        killed++;
                    }
                }

                glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_beeSSBO);
                glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                                m_activeBees * 48, beeData.data());
            }
        }
    }

    // Varroa mite: random onset every ~3000 ticks, lasts 500 ticks
    if (!m_varroaActive && m_tick - m_lastVarroaTick >= 3000 && chance(rng) < 0.02f) {
        m_varroaActive = true;
        m_varroaTicksLeft = 500;
        m_lastVarroaTick = m_tick;
        m_activeEvent = ColonyEvent::VarroaMite;
        m_eventTicksLeft = 500;
    }
    if (m_varroaActive) {
        m_varroaTicksLeft--;
        if (m_varroaTicksLeft <= 0) {
            m_varroaActive = false;
            if (m_activeEvent == ColonyEvent::VarroaMite) {
                m_activeEvent = ColonyEvent::None;
                m_eventTicksLeft = 0;
            }
        }
    }

    // Robbing: if colony is weak (pop < 200) AND flowers depleted
    if (m_stats.totalPopulation < 200 && m_stats.totalPopulation > 0) {
        bool flowersExhausted = true;
        for (const auto& f : m_flowers) {
            if (f.nectar > 0.1f) { flowersExhausted = false; break; }
        }
        if (flowersExhausted) {
            m_activeEvent = ColonyEvent::Robbing;
            m_eventTicksLeft = 100;

            // Lose honey at 0.01/tick — reduce one honey cell per tick
            if (m_hiveTex[0]) {
                std::vector<float> hiveData(HIVE_SIZE * HIVE_SIZE * 4);
                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, hiveData.data());

                for (int i = 0; i < HIVE_SIZE * HIVE_SIZE; i++) {
                    float type = hiveData[i * 4 + 0];
                    float fill = hiveData[i * 4 + 1];
                    if (std::abs(type - 0.2f) < 0.05f && fill > 0.01f) {
                        hiveData[i * 4 + 1] = std::max(fill - 0.01f, 0.0f);
                        break; // only one cell per tick
                    }
                }

                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, HIVE_SIZE, HIVE_SIZE,
                                GL_RGBA, GL_FLOAT, hiveData.data());
            }
        }
    }
}

// ── Colony statistics readback ─────────────────────────────────

void BeeColony::updateColonyStats() {
    // Only update every 50 ticks during simulation (not every tick)
    if (m_tick % 50 != 0) return;

    if (!m_beeSSBO || m_activeBees <= 0) return;

    std::vector<float> beeData(m_activeBees * 12);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_beeSSBO);
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, m_activeBees * 48, beeData.data());

    // Reset counts
    ColonyStats newStats = {};

    for (int i = 0; i < m_activeBees; i++) {
        float* b = &beeData[i * 12];
        int flagsInt = (int)b[11];
        bool alive = (flagsInt & 4) != 0;
        if (!alive) continue;

        int role = (int)b[4];
        newStats.totalPopulation++;

        switch (role) {
            case 0: newStats.foragerCount++; break;
            case 1: newStats.nurseCount++;   break;
            case 2: newStats.builderCount++; break;
            case 3: newStats.guardCount++;   break;
            case 4: newStats.heaterCount++;  break;
            case 5: newStats.scoutCount++;   break;
            case 7: newStats.droneCount++;   break;
            default: break;
        }
    }

    // Read back hive for honey/brood/temperature stats
    if (m_hiveTex[0]) {
        std::vector<float> hiveData(HIVE_SIZE * HIVE_SIZE * 4);
        glBindTexture(GL_TEXTURE_2D, hiveReadTex());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, hiveData.data());

        float honeySum = 0.0f, pollenSum = 0.0f, tempSum = 0.0f;
        int broodCells = 0, combCells = 0, tempCells = 0, honeyCells = 0;

        for (int i = 0; i < HIVE_SIZE * HIVE_SIZE; i++) {
            float type = hiveData[i * 4 + 0];
            float fill = hiveData[i * 4 + 1];
            float temp = hiveData[i * 4 + 2];

            if (type > 0.05f) combCells++;

            if (std::abs(type - 0.2f) < 0.05f) {
                honeySum += fill;
                honeyCells++;
            }
            if (std::abs(type - 0.4f) < 0.05f) {
                pollenSum += fill;
            }
            if (type >= 0.55f && type <= 0.75f) {
                broodCells++;
                tempSum += temp;
                tempCells++;
            }
        }

        newStats.honeyReserves = honeySum;
        newStats.pollenReserves = pollenSum;
        newStats.broodCount = broodCells;
        newStats.combCells = combCells;
        newStats.avgTemperature = (tempCells > 0) ? tempSum / tempCells : 0.0f;
        newStats.honeyCapacity = (float)honeyCells; // each honey cell can hold 1.0
    }

    m_stats = newStats;

    // Record history for graphs
    m_histPopulation[m_historyIdx] = (float)newStats.totalPopulation;
    m_histHoney[m_historyIdx] = newStats.honeyReserves;
    m_histBrood[m_historyIdx] = (float)newStats.broodCount;
    m_histTemperature[m_historyIdx] = newStats.avgTemperature;
    m_histForagers[m_historyIdx] = (float)newStats.foragerCount;
    m_histNurses[m_historyIdx] = (float)newStats.nurseCount;
    m_histGuards[m_historyIdx] = (float)newStats.guardCount;
    m_historyIdx = (m_historyIdx + 1) % STATS_HISTORY_SIZE;
    if (m_historyCount < STATS_HISTORY_SIZE) m_historyCount++;
}

// ── Orchestrate all CPU per-tick logic ─────────────────────────

void BeeColony::cpuTickLogic() {
    updateSeason();
    updateFlowerTick();

    // Update stats periodically for predator/event decisions
    updateColonyStats();

    // Predators and events only run outside preseed and not every tick
    if (!m_preseeding && m_tick % 10 == 0) {
        updatePredators();
        updateEvents();
    }
}

// ── Shader compilation ──────────────────────────────────────────

void BeeColony::compileHiveUpdate() {
    if (m_hiveUpdateProgram) { glDeleteProgram(m_hiveUpdateProgram); m_hiveUpdateProgram = 0; }
    std::string src = buildBeeShaderPreamble(HIVE_SIZE, MAX_BEES) + buildHiveUpdateShaderBody();
    m_hiveUpdateProgram = compileComputeShader(src, m_lastError);
}

void BeeColony::compileBeeBehaviour() {
    if (m_beeBehaviourProgram) { glDeleteProgram(m_beeBehaviourProgram); m_beeBehaviourProgram = 0; }
    std::string src = buildBeeShaderPreamble(HIVE_SIZE, MAX_BEES) + buildBeeBehaviourShaderBody();
    m_beeBehaviourProgram = compileComputeShader(src, m_lastError);
}

void BeeColony::compileComposite() {
    if (m_compositeProgram) { glDeleteProgram(m_compositeProgram); m_compositeProgram = 0; }
    std::string src = buildBeeShaderPreamble(HIVE_SIZE, MAX_BEES) + buildBeeCompositeShaderBody();
    m_compositeProgram = compileComputeShader(src, m_lastError);
}

// ── Hive grid dispatch (ping-pong update) ───────────────────────

void BeeColony::compositeDisplay(int w, int h) {
    if (!m_compositeProgram) return;

    // Ensure display texture
    if (m_viewW != w || m_viewH != h || !m_displayTex) {
        if (m_displayTex) glDeleteTextures(1, &m_displayTex);
        glGenTextures(1, &m_displayTex);
        glBindTexture(GL_TEXTURE_2D, m_displayTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_viewW = w; m_viewH = h;
    }

    glUseProgram(m_compositeProgram);

    // Output display image
    glBindImageTexture(0, m_displayTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);

    // Bind hive grid texture (read)
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, hiveReadTex());
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_hive"), 1);

    // Bind bee SSBO at binding point 0
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_beeSSBO);

    // Bind flower UBO at binding point 1
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_flowerUBO);

    // Uniforms
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_hive_size"), HIVE_SIZE);
    glUniform2i(glGetUniformLocation(m_compositeProgram, "u_resolution"), w, h);
    glUniform2f(glGetUniformLocation(m_compositeProgram, "u_center"), (float)m_centerX, (float)m_centerY);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_zoom"), (float)m_zoom);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_display_mode"), (int)m_displayMode);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_tick"), m_tick);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_bee_count"), m_activeBees);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_flower_count"), (int)m_flowers.size());
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_target_temp"), m_targetTemp);

    // Phase 3-4 uniforms for stats display
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_season"), m_season);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_outside_temp"), m_outsideTemp);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_is_raining"), m_isRaining ? 1 : 0);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_active_event"), (int)m_activeEvent);

    // Colony stats as uniforms for Mode 4
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_population"), m_stats.totalPopulation);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_honey_reserves"), m_stats.honeyReserves);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_pollen_reserves"), m_stats.pollenReserves);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_avg_brood_temp"), m_stats.avgTemperature);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_brood_count"), m_stats.broodCount);

    // Role counts for Mode 4 bars
    float roleCounts[8] = {
        (float)m_stats.foragerCount, (float)m_stats.nurseCount,
        (float)m_stats.builderCount, (float)m_stats.guardCount,
        (float)m_stats.heaterCount,  (float)m_stats.scoutCount,
        0.0f, (float)m_stats.droneCount
    };
    glUniform1fv(glGetUniformLocation(m_compositeProgram, "u_role_counts"), 8, roleCounts);

    glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    glActiveTexture(GL_TEXTURE0);
}

// ── Main dispatch (called every frame) ──────────────────────────

void BeeColony::dispatchCompute(int w, int h) {
    if (!m_colormapReady) {
        m_colormap.init();
        m_colormapReady = true;
    }

    // First-time setup: allocate textures, compile shaders
    if (!m_hiveTex[0]) {
        allocateTextures();
        compileHiveUpdate();
        compileBeeBehaviour();
        compileComposite();
    }

    // Initialize hive if dirty (first run or reset)
    if (m_hiveDirty) {
        m_hiveDirty = false;
        m_tick = 0;
        m_season = 0;
        m_activeBees = 0;

        // Re-zero hive textures
        std::vector<float> zeros(HIVE_SIZE * HIVE_SIZE * 4, 0.0f);
        for (int i = 0; i < 2; i++) {
            glBindTexture(GL_TEXTURE_2D, m_hiveTex[i]);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, HIVE_SIZE, HIVE_SIZE,
                            GL_RGBA, GL_FLOAT, zeros.data());
        }

        // Initialize hive grid with comb, honey, brood
        initHive();

        // Spawn initial colony
        spawnBees();

        // Generate flower patches
        updateFlowers();

        // Start pre-seeding
        // Don't auto-preseed — let user click Play or Pre-seed button
        m_preseeding = false;
        m_preseedProgress = 0;
    }

    // Pre-seeding: run many ticks per frame without full compositing
    if (m_preseeding) {
        int batchSize = 10; // small batches to stay responsive
        int remaining = m_preseedTicks - m_preseedProgress;
        int toRun = std::min(batchSize, remaining);

        for (int t = 0; t < toRun; t++) {
            // CPU per-tick logic (season, flowers, stats)
            cpuTickLogic();

            // Dispatch hive update
            if (m_hiveUpdateProgram) {
                glUseProgram(m_hiveUpdateProgram);
                glBindImageTexture(0, hiveWriteTex(), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_hive_prev"), 1);
                glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_hive_size"), HIVE_SIZE);
                glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_tick"), m_tick);
                glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_target_temp"), m_targetTemp);
                glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_outside_temp"), m_outsideTemp);
                glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_varroa_active"), m_varroaActive ? 1 : 0);
                glDispatchCompute((HIVE_SIZE + 15) / 16, (HIVE_SIZE + 15) / 16, 1);
                glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
                hiveSwap();
            }

            // Dispatch bee behaviour
            if (m_beeBehaviourProgram && m_activeBees > 0) {
                glUseProgram(m_beeBehaviourProgram);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive"), 1);
                glBindImageTexture(0, hiveWriteTex(), 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA32F);
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_beeSSBO);
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_flowerUBO);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive_size"), HIVE_SIZE);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_tick"), m_tick);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_bee_count"), m_activeBees);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_range"), m_foragerRange);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_aggression"), m_guardAggression);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_target_temp"), m_targetTemp);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_flower_count"), (int)m_flowers.size());
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_is_raining"), m_isRaining ? 1 : 0);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_season"), m_season);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_drone_production"), m_droneProduction);
                float totalPct = m_foragerPct + m_nursePct + m_builderPct +
                                 m_guardPct + m_heaterPct + m_scoutPct;
                if (totalPct < 0.001f) totalPct = 100.0f;
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_pct"), m_foragerPct / totalPct);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_nurse_pct"), m_nursePct / totalPct);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_builder_pct"), m_builderPct / totalPct);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_pct"), m_guardPct / totalPct);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_heater_pct"), m_heaterPct / totalPct);
                glDispatchCompute((m_activeBees + 255) / 256, 1, 1);
                glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
            }

            m_tick++;
            m_season = (m_tick / 1000) % 4;
        }

        m_preseedProgress += toRun;
        if (m_preseedProgress >= m_preseedTicks) {
            m_preseeding = false;
            m_playing = false;
        }

        // Still composite so user sees progress
        compositeDisplay(w, h);
        return;
    }

    // Normal simulation: advance if playing
    if (m_playing) {
        for (int t = 0; t < m_ticksPerFrame; t++) {
            // CPU per-tick logic
            cpuTickLogic();

            // Dispatch hive update
            if (m_hiveUpdateProgram) {
                glUseProgram(m_hiveUpdateProgram);
                glBindImageTexture(0, hiveWriteTex(), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_hive_prev"), 1);
                glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_hive_size"), HIVE_SIZE);
                glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_tick"), m_tick);
                glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_target_temp"), m_targetTemp);
                glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_outside_temp"), m_outsideTemp);
                glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_varroa_active"), m_varroaActive ? 1 : 0);
                glDispatchCompute((HIVE_SIZE + 15) / 16, (HIVE_SIZE + 15) / 16, 1);
                glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
                hiveSwap();
            }

            // Dispatch bee behaviour
            if (m_beeBehaviourProgram && m_activeBees > 0) {
                glUseProgram(m_beeBehaviourProgram);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive"), 1);
                glBindImageTexture(0, hiveWriteTex(), 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA32F);
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_beeSSBO);
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_flowerUBO);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive_size"), HIVE_SIZE);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_tick"), m_tick);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_bee_count"), m_activeBees);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_range"), m_foragerRange);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_aggression"), m_guardAggression);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_target_temp"), m_targetTemp);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_flower_count"), (int)m_flowers.size());
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_is_raining"), m_isRaining ? 1 : 0);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_season"), m_season);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_drone_production"), m_droneProduction);
                float totalPct = m_foragerPct + m_nursePct + m_builderPct +
                                 m_guardPct + m_heaterPct + m_scoutPct;
                if (totalPct < 0.001f) totalPct = 100.0f;
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_pct"), m_foragerPct / totalPct);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_nurse_pct"), m_nursePct / totalPct);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_builder_pct"), m_builderPct / totalPct);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_pct"), m_guardPct / totalPct);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_heater_pct"), m_heaterPct / totalPct);
                glDispatchCompute((m_activeBees + 255) / 256, 1, 1);
                glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
            }

            m_tick++;
            m_season = (m_tick / 1000) % 4;
        }
    }

    // Always composite the display
    compositeDisplay(w, h);
}

// ── Public tick for testing ─────────────────────────────────────

void BeeColony::advanceTick() {
    // CPU per-tick logic
    cpuTickLogic();

    // Dispatch hive update
    if (m_hiveUpdateProgram) {
        glUseProgram(m_hiveUpdateProgram);
        glBindImageTexture(0, hiveWriteTex(), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, hiveReadTex());
        glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_hive_prev"), 1);
        glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_hive_size"), HIVE_SIZE);
        glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_tick"), m_tick);
        glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_target_temp"), m_targetTemp);
        glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_outside_temp"), m_outsideTemp);
        glUniform1i(glGetUniformLocation(m_hiveUpdateProgram, "u_varroa_active"), m_varroaActive ? 1 : 0);
        glDispatchCompute((HIVE_SIZE + 15) / 16, (HIVE_SIZE + 15) / 16, 1);
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
        hiveSwap();
    }

    // Dispatch bee behaviour
    if (m_beeBehaviourProgram && m_activeBees > 0) {
        glUseProgram(m_beeBehaviourProgram);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, hiveReadTex());
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive"), 1);
        glBindImageTexture(0, hiveWriteTex(), 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA32F);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_beeSSBO);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_flowerUBO);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive_size"), HIVE_SIZE);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_tick"), m_tick);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_bee_count"), m_activeBees);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_range"), m_foragerRange);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_aggression"), m_guardAggression);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_target_temp"), m_targetTemp);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_flower_count"), (int)m_flowers.size());
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_is_raining"), m_isRaining ? 1 : 0);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_season"), m_season);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_drone_production"), m_droneProduction);
        float totalPct = m_foragerPct + m_nursePct + m_builderPct +
                         m_guardPct + m_heaterPct + m_scoutPct;
        if (totalPct < 0.001f) totalPct = 100.0f;
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_pct"), m_foragerPct / totalPct);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_nurse_pct"), m_nursePct / totalPct);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_builder_pct"), m_builderPct / totalPct);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_pct"), m_guardPct / totalPct);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_heater_pct"), m_heaterPct / totalPct);
        glDispatchCompute((m_activeBees + 255) / 256, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    }

    m_tick++;
    m_season = (m_tick / 1000) % 4;
}

// ── Custom UI ───────────────────────────────────────────────────

void BeeColony::drawCustomUI() {
    // Display mode dropdown
    int mode = (int)m_displayMode;
    if (ImGui::BeginCombo("View Mode", BEE_DISPLAY_MODE_NAMES[mode])) {
        for (int i = 0; i < (int)BeeDisplayMode::COUNT; i++) {
            if (ImGui::Selectable(BEE_DISPLAY_MODE_NAMES[i], i == mode)) {
                m_displayMode = (BeeDisplayMode)i;
            }
        }
        ImGui::EndCombo();
    }

    // Simulation controls
    if (ImGui::CollapsingHeader("Simulation", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Pre-seed progress
        if (m_preseeding) {
            float pct = (m_preseedTicks > 0)
                ? (float)m_preseedProgress / (float)m_preseedTicks
                : 0.0f;
            char buf[64];
            snprintf(buf, sizeof(buf), "Pre-seeding: %d/%d (%.0f%%)",
                     m_preseedProgress, m_preseedTicks, pct * 100);
            ImGui::ProgressBar(pct, ImVec2(-1, 0), buf);
            ImGui::Text("Tick %d  [%s]", m_tick, SEASON_NAMES[m_season]);
        } else {
            // Play / Pause / Step
            if (ImGui::Button(m_playing ? "Pause" : "Play")) {
                m_playing = !m_playing;
            }
            ImGui::SameLine();
            if (ImGui::Button("Step")) {
                advanceTick();
            }
            ImGui::SameLine();
            if (ImGui::Button("Pre-seed")) {
                m_preseedTicks = 2000;
                m_preseeding = true;
                m_preseedProgress = 0;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Run 2000 ticks (~half a year) to develop the colony.");
            }

            // Speed slider
            ImGui::SliderInt("Ticks/Frame", &m_ticksPerFrame, 1, 50);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Each tick = ~1 minute. 4000 ticks = 1 year.");
            }

            // Tick + Season
            ImGui::Text("Tick: %d  [%s]", m_tick, SEASON_NAMES[m_season]);
        }
    }

    // Role ratio sliders with auto-normalize
    if (ImGui::CollapsingHeader("Role Ratios", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Track which slider changed for proportional auto-normalize
        static int lastChanged = -1;
        float* pcts[] = { &m_foragerPct, &m_nursePct, &m_builderPct,
                          &m_guardPct, &m_heaterPct, &m_scoutPct };
        const char* labels[] = { "Forager %", "Nurse %", "Builder %",
                                 "Guard %", "Heater %", "Scout %" };

        for (int i = 0; i < 6; i++) {
            float oldVal = *pcts[i];
            ImGui::SliderFloat(labels[i], pcts[i], 0, 100, "%.0f");
            if (*pcts[i] != oldVal) {
                lastChanged = i;
                // Auto-normalize: scale others proportionally to maintain 100%
                float newVal = *pcts[i];
                float othersSum = 0.0f;
                for (int j = 0; j < 6; j++) {
                    if (j != i) othersSum += *pcts[j];
                }
                float remaining = 100.0f - newVal;
                if (othersSum > 0.001f && remaining >= 0.0f) {
                    float scale = remaining / othersSum;
                    for (int j = 0; j < 6; j++) {
                        if (j != i) *pcts[j] *= scale;
                    }
                }
            }
        }

        float total = m_foragerPct + m_nursePct + m_builderPct +
                      m_guardPct + m_heaterPct + m_scoutPct;
        ImGui::Text("Total: %.0f%%", total);

        // Drone production toggle
        bool droneOn = m_droneProduction > 0.5f;
        if (ImGui::Checkbox("Drone Production", &droneOn)) {
            m_droneProduction = droneOn ? 1.0f : 0.0f;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("When on, 10%% of new adults become drones instead of workers.");
        }
    }

    // Colony stats
    if (ImGui::CollapsingHeader("Colony Stats", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Stats are updated by cpuTickLogic() periodically

        // Display stats
        ImGui::Text("Population: %d", m_stats.totalPopulation);

        // Role breakdown with colored bars
        const int roleCounts[] = {
            m_stats.foragerCount, m_stats.nurseCount, m_stats.builderCount,
            m_stats.guardCount, m_stats.heaterCount, m_stats.scoutCount,
            m_stats.droneCount
        };
        const char* roleLabels[] = {
            "Forager", "Nurse", "Builder", "Guard", "Heater", "Scout", "Drone"
        };

        for (int i = 0; i < 7; i++) {
            float pct = (m_stats.totalPopulation > 0)
                ? (float)roleCounts[i] / m_stats.totalPopulation
                : 0.0f;
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ROLE_COLORS[i]);
            char label[64];
            snprintf(label, sizeof(label), "%s: %d (%.0f%%)", roleLabels[i], roleCounts[i], pct * 100);
            ImGui::ProgressBar(pct, ImVec2(-1, 0), label);
            ImGui::PopStyleColor();
        }

        ImGui::Separator();
        ImGui::Text("Honey reserves: %.1f", m_stats.honeyReserves);
        ImGui::Text("Pollen reserves: %.1f", m_stats.pollenReserves);
        ImGui::Text("Brood cells: %d", m_stats.broodCount);
        ImGui::Text("Comb cells: %d", m_stats.combCells);
        ImGui::Text("Brood avg temp: %.1f C (target %.0f C)",
                     m_stats.avgTemperature, m_targetTemp);

        // Season + weather
        ImGui::Separator();
        ImGui::Text("Season: %s (outside %.1f C)", SEASON_NAMES[m_season], m_outsideTemp);
        if (m_isRaining) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.3f, 0.5f, 1.0f, 1.0f), "[RAIN]");
        }
        if (m_season == 3) {
            ImGui::TextColored(ImVec4(0.6f, 0.7f, 1.0f, 1.0f),
                               "Winter: no foraging, colony survives on honey stores");
        }

        // Flower info
        int knownFlowers = 0;
        for (const auto& f : m_flowers) {
            if (f.known) knownFlowers++;
        }
        ImGui::Text("Flowers: %d known / %d total (seasonal: %.0f%%)",
                     knownFlowers, (int)m_flowers.size(), m_seasonFactor * 100.0f);

        // Active events
        if (m_activeEvent != ColonyEvent::None) {
            ImGui::Separator();
            ImVec4 eventColor = {1.0f, 0.5f, 0.2f, 1.0f};
            if (m_activeEvent == ColonyEvent::VarroaMite) eventColor = {1.0f, 0.2f, 0.2f, 1.0f};
            if (m_activeEvent == ColonyEvent::Swarming) eventColor = {1.0f, 1.0f, 0.2f, 1.0f};
            ImGui::TextColored(eventColor, "EVENT: %s (%d ticks left)",
                               COLONY_EVENT_NAMES[(int)m_activeEvent], m_eventTicksLeft);
        }
        if (m_varroaActive) {
            ImGui::TextColored(ImVec4(1, 0.2f, 0.2f, 1),
                               "Varroa mite active! Larva mortality +50%% (%d ticks left)",
                               m_varroaTicksLeft);
        }
    }

    // Error display
    if (!m_lastError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
        ImGui::TextWrapped("Error: %s", m_lastError.c_str());
        ImGui::PopStyleColor();
    }
}

// ── Stats Panel (right-hand pane with graphs) ──────────────────

void BeeColony::drawStatsPanel() {
    if (m_historyCount < 2) {
        ImGui::TextDisabled("Collecting data... (press Play)");
        return;
    }

    int count = m_historyCount;
    int startIdx = (m_historyIdx - count + STATS_HISTORY_SIZE) % STATS_HISTORY_SIZE;

    // Helper to get history value at sequential index i
    auto getVal = [&](const float* buf, int i) -> float {
        return buf[(startIdx + i) % STATS_HISTORY_SIZE];
    };

    // Build sequential arrays for ImPlot
    static std::vector<float> xs, popY, honeyY, broodY, tempY, foragerY, nurseY, guardY;
    xs.resize(count); popY.resize(count); honeyY.resize(count); broodY.resize(count);
    tempY.resize(count); foragerY.resize(count); nurseY.resize(count); guardY.resize(count);

    for (int i = 0; i < count; i++) {
        xs[i] = (float)i;
        popY[i] = getVal(m_histPopulation, i);
        honeyY[i] = getVal(m_histHoney, i);
        broodY[i] = getVal(m_histBrood, i);
        tempY[i] = getVal(m_histTemperature, i);
        foragerY[i] = getVal(m_histForagers, i);
        nurseY[i] = getVal(m_histNurses, i);
        guardY[i] = getVal(m_histGuards, i);
    }

    float panelW = ImGui::GetContentRegionAvail().x;
    float graphH = 120;

    // Population graph
    if (ImPlot::BeginPlot("##population", ImVec2(panelW, graphH), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("", "Bees", ImPlotAxisFlags_NoLabel, ImPlotAxisFlags_AutoFit);
        ImPlot::SetupAxisLimits(ImAxis_X1, 0, (double)count, ImPlotCond_Always);
        ImPlot::PushStyleColor(ImPlotCol_Line, ImVec4(1.0f, 0.8f, 0.2f, 1.0f));
        ImPlot::PlotLine("Total", xs.data(), popY.data(), count);
        ImPlot::PopStyleColor();
        ImPlot::PushStyleColor(ImPlotCol_Line, ImVec4(1.0f, 0.3f, 0.3f, 1.0f));
        ImPlot::PlotLine("Foragers", xs.data(), foragerY.data(), count);
        ImPlot::PopStyleColor();
        ImPlot::PushStyleColor(ImPlotCol_Line, ImVec4(0.3f, 0.5f, 1.0f, 1.0f));
        ImPlot::PlotLine("Nurses", xs.data(), nurseY.data(), count);
        ImPlot::PopStyleColor();
        ImPlot::PushStyleColor(ImPlotCol_Line, ImVec4(0.3f, 0.9f, 0.3f, 1.0f));
        ImPlot::PlotLine("Guards", xs.data(), guardY.data(), count);
        ImPlot::PopStyleColor();
        ImPlot::EndPlot();
    }
    ImGui::Text("Population: %d", m_stats.totalPopulation);

    ImGui::Separator();

    // Honey reserves graph
    if (ImPlot::BeginPlot("##honey", ImVec2(panelW, graphH), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("", "Honey", ImPlotAxisFlags_NoLabel, ImPlotAxisFlags_AutoFit);
        ImPlot::SetupAxisLimits(ImAxis_X1, 0, (double)count, ImPlotCond_Always);
        ImPlot::PushStyleColor(ImPlotCol_Line, ImVec4(1.0f, 0.75f, 0.0f, 1.0f));
        ImPlot::PlotLine("Honey", xs.data(), honeyY.data(), count);
        ImPlot::PopStyleColor();
        ImPlot::EndPlot();
    }
    ImGui::Text("Honey: %.1f / %.0f", m_stats.honeyReserves, m_stats.honeyCapacity);

    ImGui::Separator();

    // Brood + Temperature graph
    if (ImPlot::BeginPlot("##brood_temp", ImVec2(panelW, graphH), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("", "", ImPlotAxisFlags_NoLabel, ImPlotAxisFlags_AutoFit);
        ImPlot::SetupAxisLimits(ImAxis_X1, 0, (double)count, ImPlotCond_Always);
        ImPlot::PushStyleColor(ImPlotCol_Line, ImVec4(0.9f, 0.9f, 0.9f, 1.0f));
        ImPlot::PlotLine("Brood", xs.data(), broodY.data(), count);
        ImPlot::PopStyleColor();
        ImPlot::PushStyleColor(ImPlotCol_Line, ImVec4(1.0f, 0.4f, 0.2f, 1.0f));
        ImPlot::PlotLine("Temp", xs.data(), tempY.data(), count);
        ImPlot::PopStyleColor();
        ImPlot::EndPlot();
    }
    ImGui::Text("Brood: %d  Temp: %.1f C (target: %.1f)",
                m_stats.broodCount, m_stats.avgTemperature, m_targetTemp);

    ImGui::Separator();

    // Role distribution bar
    ImGui::Text("Role Distribution:");
    float total = (float)std::max(m_stats.totalPopulation, 1);
    struct RoleBar { const char* name; int count; ImU32 color; };
    RoleBar roles[] = {
        {"Forager", m_stats.foragerCount, IM_COL32(255, 80, 80, 255)},
        {"Nurse",   m_stats.nurseCount,   IM_COL32(80, 130, 255, 255)},
        {"Builder", m_stats.builderCount, IM_COL32(255, 220, 50, 255)},
        {"Guard",   m_stats.guardCount,   IM_COL32(80, 220, 80, 255)},
        {"Heater",  m_stats.heaterCount,  IM_COL32(255, 160, 50, 255)},
        {"Scout",   m_stats.scoutCount,   IM_COL32(180, 80, 255, 255)},
        {"Drone",   m_stats.droneCount,   IM_COL32(150, 150, 150, 255)},
    };
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec2 barPos = ImGui::GetCursorScreenPos();
    float barW = panelW - 10;
    float barH = 20;
    float x = barPos.x;
    for (auto& r : roles) {
        float w = (r.count / total) * barW;
        if (w > 1.0f) {
            draw->AddRectFilled(ImVec2(x, barPos.y), ImVec2(x + w, barPos.y + barH), r.color);
            if (w > 30) {
                char lbl[32];
                snprintf(lbl, sizeof(lbl), "%s:%d", r.name, r.count);
                draw->AddText(ImVec2(x + 2, barPos.y + 2), IM_COL32(0, 0, 0, 255), lbl);
            }
        }
        x += w;
    }
    ImGui::Dummy(ImVec2(barW, barH + 5));

    // Season + events
    const char* seasons[] = {"Spring", "Summer", "Autumn", "Winter"};
    int seasonIdx = (m_tick / 1000) % 4;
    ImGui::Text("Season: %s (tick %d)", seasons[seasonIdx], m_tick);
    if (m_activeEvent != ColonyEvent::None) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
        ImGui::Text("EVENT: %s (%d ticks left)", COLONY_EVENT_NAMES[(int)m_activeEvent], m_eventTicksLeft);
        ImGui::PopStyleColor();
    }
}

// ── Interaction ─────────────────────────────────────────────────

void BeeColony::onScroll(double, double yoff, bool, bool, bool) {
    // Zoom into hive
    m_zoom *= (yoff > 0) ? 1.1 : 0.9;
    m_zoom = std::max(0.5, std::min(20.0, m_zoom));
}

void BeeColony::onDrag(double dx, double dy) {
    // Pan the view
    double scale = 1.0 / (m_zoom * std::max(m_viewW, 1));
    m_centerX -= dx * scale;
    m_centerY += dy * scale;
}

void BeeColony::onKeyPress(int) {
    // No key controls yet
}
