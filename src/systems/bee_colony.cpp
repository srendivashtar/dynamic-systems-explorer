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

    // Flower uniform buffer (max 20 patches, 24 bytes each = 6 floats)
    if (!m_flowerUBO) {
        glGenBuffers(1, &m_flowerUBO);
    }
    std::vector<float> flowerZeros(MAX_FLOWERS * 6, 0.0f);
    glBindBuffer(GL_UNIFORM_BUFFER, m_flowerUBO);
    glBufferData(GL_UNIFORM_BUFFER, MAX_FLOWERS * 6 * sizeof(float),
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

    // Upload flower data to UBO
    // Each patch: pos.x, pos.y, nectar, pollen, quality, known (6 floats)
    std::vector<float> flowerData(MAX_FLOWERS * 6, 0.0f);
    for (int i = 0; i < std::min((int)m_flowers.size(), MAX_FLOWERS); i++) {
        flowerData[i * 6 + 0] = m_flowers[i].pos.x;
        flowerData[i * 6 + 1] = m_flowers[i].pos.y;
        flowerData[i * 6 + 2] = m_flowers[i].nectar;
        flowerData[i * 6 + 3] = m_flowers[i].pollen;
        flowerData[i * 6 + 4] = m_flowers[i].quality;
        flowerData[i * 6 + 5] = (float)m_flowers[i].known;
    }

    glBindBuffer(GL_UNIFORM_BUFFER, m_flowerUBO);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, MAX_FLOWERS * 6 * sizeof(float),
                    flowerData.data());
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
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, m_flowerUBO);

    // Uniforms
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_hive_size"), HIVE_SIZE);
    glUniform2i(glGetUniformLocation(m_compositeProgram, "u_resolution"), w, h);
    glUniform2f(glGetUniformLocation(m_compositeProgram, "u_center"), (float)m_centerX, (float)m_centerY);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_zoom"), (float)m_zoom);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_display_mode"), (int)m_displayMode);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_tick"), m_tick);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_active_bees"), m_activeBees);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_flower_count"), (int)m_flowers.size());
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_target_temp"), m_targetTemp);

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
        m_preseedTicks = 2000;
        m_preseeding = (m_preseedTicks > 0);
        m_preseedProgress = 0;
    }

    // Pre-seeding: run many ticks per frame without full compositing
    if (m_preseeding) {
        int batchSize = 200; // ticks per frame during preseed
        int remaining = m_preseedTicks - m_preseedProgress;
        int toRun = std::min(batchSize, remaining);

        for (int t = 0; t < toRun; t++) {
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
                // Outside temperature: seasonal cycle
                float outsideTemp = 20.0f + 10.0f * std::sin(2.0f * 3.14159265f * m_tick / 4000.0f);
                glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_outside_temp"), outsideTemp);
                glDispatchCompute((HIVE_SIZE + 15) / 16, (HIVE_SIZE + 15) / 16, 1);
                glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
                hiveSwap();
            }

            // Dispatch bee behaviour
            if (m_beeBehaviourProgram && m_activeBees > 0) {
                glUseProgram(m_beeBehaviourProgram);
                // Bind hive for read (as texture)
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, hiveReadTex());
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive"), 1);
                // Bind hive for write (as image)
                glBindImageTexture(0, hiveWriteTex(), 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA32F);
                // Bee SSBO at binding 0
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_beeSSBO);
                // Flower UBO at binding 1
                glBindBufferBase(GL_UNIFORM_BUFFER, 1, m_flowerUBO);
                // Uniforms
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive_size"), HIVE_SIZE);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_tick"), m_tick);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_active_bees"), m_activeBees);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_range"), m_foragerRange);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_aggression"), m_guardAggression);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_target_temp"), m_targetTemp);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_flower_count"), (int)m_flowers.size());
                // One thread per active bee (1D dispatch)
                glDispatchCompute((m_activeBees + 63) / 64, 1, 1);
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
                float outsideTemp = 20.0f + 10.0f * std::sin(2.0f * 3.14159265f * m_tick / 4000.0f);
                glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_outside_temp"), outsideTemp);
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
                glBindBufferBase(GL_UNIFORM_BUFFER, 1, m_flowerUBO);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive_size"), HIVE_SIZE);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_tick"), m_tick);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_active_bees"), m_activeBees);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_range"), m_foragerRange);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_aggression"), m_guardAggression);
                glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_target_temp"), m_targetTemp);
                glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_flower_count"), (int)m_flowers.size());
                glDispatchCompute((m_activeBees + 63) / 64, 1, 1);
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
        float outsideTemp = 20.0f + 10.0f * std::sin(2.0f * 3.14159265f * m_tick / 4000.0f);
        glUniform1f(glGetUniformLocation(m_hiveUpdateProgram, "u_outside_temp"), outsideTemp);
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
        glBindBufferBase(GL_UNIFORM_BUFFER, 1, m_flowerUBO);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_hive_size"), HIVE_SIZE);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_tick"), m_tick);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_active_bees"), m_activeBees);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_forager_range"), m_foragerRange);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_guard_aggression"), m_guardAggression);
        glUniform1f(glGetUniformLocation(m_beeBehaviourProgram, "u_target_temp"), m_targetTemp);
        glUniform1i(glGetUniformLocation(m_beeBehaviourProgram, "u_flower_count"), (int)m_flowers.size());
        glDispatchCompute((m_activeBees + 63) / 64, 1, 1);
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
        bool changed = false;
        changed |= ImGui::SliderFloat("Forager %", &m_foragerPct, 0, 100, "%.0f");
        changed |= ImGui::SliderFloat("Nurse %",   &m_nursePct,   0, 100, "%.0f");
        changed |= ImGui::SliderFloat("Builder %", &m_builderPct, 0, 100, "%.0f");
        changed |= ImGui::SliderFloat("Guard %",   &m_guardPct,   0, 100, "%.0f");
        changed |= ImGui::SliderFloat("Heater %",  &m_heaterPct,  0, 100, "%.0f");
        changed |= ImGui::SliderFloat("Scout %",   &m_scoutPct,   0, 100, "%.0f");

        // Auto-normalize to 100%
        float total = m_foragerPct + m_nursePct + m_builderPct +
                      m_guardPct + m_heaterPct + m_scoutPct;
        if (total > 0.001f) {
            ImGui::Text("Total: %.0f%%", total);
            if (std::abs(total - 100.0f) > 0.1f) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Normalize")) {
                    float scale = 100.0f / total;
                    m_foragerPct *= scale;
                    m_nursePct   *= scale;
                    m_builderPct *= scale;
                    m_guardPct   *= scale;
                    m_heaterPct  *= scale;
                    m_scoutPct   *= scale;
                }
            }
        }
    }

    // Colony stats
    if (ImGui::CollapsingHeader("Colony Stats", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Read back bee SSBO to compute stats (every ~30 frames to avoid GPU stalls)
        // Use a simple frame counter to throttle readback
        static int statsFrame = 0;
        statsFrame++;
        if (statsFrame % 30 == 0 && m_beeSSBO && m_activeBees > 0) {
            std::vector<float> beeData(m_activeBees * 12);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_beeSSBO);
            glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                               m_activeBees * 48, beeData.data());

            // Reset stats
            m_stats = {};
            for (int i = 0; i < m_activeBees; i++) {
                float* b = &beeData[i * 12];
                float flags = b[11];
                int flagsInt = (int)flags;
                bool alive = (flagsInt & 4) != 0; // bit2 = alive
                if (!alive) continue;

                int role = (int)b[4];
                m_stats.totalPopulation++;

                switch (role) {
                    case 0: m_stats.foragerCount++; break;
                    case 1: m_stats.nurseCount++;   break;
                    case 2: m_stats.builderCount++; break;
                    case 3: m_stats.guardCount++;   break;
                    case 4: m_stats.heaterCount++;  break;
                    case 5: m_stats.scoutCount++;   break;
                    case 7: m_stats.droneCount++;   break;
                    default: break;
                }
            }

            // Read back hive for honey/brood/temperature stats
            std::vector<float> hiveData(HIVE_SIZE * HIVE_SIZE * 4);
            glBindTexture(GL_TEXTURE_2D, hiveReadTex());
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, hiveData.data());

            float honeySum = 0.0f;
            float pollenSum = 0.0f;
            float tempSum = 0.0f;
            int broodCells = 0;
            int combCells = 0;
            int tempCells = 0;

            for (int i = 0; i < HIVE_SIZE * HIVE_SIZE; i++) {
                float type = hiveData[i * 4 + 0];
                float fill = hiveData[i * 4 + 1];
                float temp = hiveData[i * 4 + 2];

                if (type > 0.05f) combCells++;  // any non-empty cell

                if (std::abs(type - 0.2f) < 0.05f) {
                    honeySum += fill;  // honey cell
                }
                if (std::abs(type - 0.4f) < 0.05f) {
                    pollenSum += fill;  // pollen cell
                }
                if (type >= 0.55f && type <= 0.75f) {
                    broodCells++;  // brood stages
                    tempSum += temp;
                    tempCells++;
                }
            }

            m_stats.honeyReserves = honeySum;
            m_stats.pollenReserves = pollenSum;
            m_stats.broodCount = broodCells;
            m_stats.combCells = combCells;
            m_stats.avgTemperature = (tempCells > 0) ? tempSum / tempCells : 0.0f;
        }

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
        ImGui::Text("Brood avg temp: %.1f C", m_stats.avgTemperature);

        // Season indicator
        ImGui::Separator();
        float outsideTemp = 20.0f + 10.0f * std::sin(2.0f * 3.14159265f * m_tick / 4000.0f);
        ImGui::Text("Season: %s (outside %.1f C)", SEASON_NAMES[m_season], outsideTemp);

        // Flower info
        int knownFlowers = 0;
        for (const auto& f : m_flowers) {
            if (f.known) knownFlowers++;
        }
        ImGui::Text("Flowers: %d known / %d total", knownFlowers, (int)m_flowers.size());
    }

    // Error display
    if (!m_lastError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
        ImGui::TextWrapped("Error: %s", m_lastError.c_str());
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
