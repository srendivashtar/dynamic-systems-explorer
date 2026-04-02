// Island Simulator Integration Test Suite
// Verifies each layer produces meaningful output with:
// 1. Non-zero mean on active cells
// 2. Spatial variation (range above threshold)
// 3. Temporal dynamics (values change between tick checkpoints)
// 4. No NaN/Inf instability
// 5. Cross-layer coupling effects

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <string>

#include "systems/island_simulator.h"

static std::ofstream g_log;
static int g_pass = 0, g_fail = 0;

static void log(const std::string& msg) {
    std::cout << msg << std::endl;
    if (g_log.is_open()) { g_log << msg << std::endl; g_log.flush(); }
}

struct Stats {
    float minV = 1e30f, maxV = -1e30f, sum = 0;
    int count = 0, nonZero = 0, nanCount = 0;
    void add(float v) {
        if (std::isnan(v) || std::isinf(v)) { nanCount++; return; }
        minV = std::min(minV, v); maxV = std::max(maxV, v);
        sum += v; count++;
        if (std::abs(v) > 1e-10f) nonZero++;
    }
    float mean() const { return count > 0 ? sum / count : 0; }
    float range() const { return count > 0 ? maxV - minV : 0; }
    float nzPct() const { return count > 0 ? 100.0f * nonZero / count : 0; }
};

static Stats readChannel(GLuint tex, int res, int ch) {
    std::vector<float> data(res * res * 4);
    glBindTexture(GL_TEXTURE_2D, tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, data.data());
    Stats s;
    for (int i = 0; i < res * res; i++) s.add(data[i * 4 + ch]);
    return s;
}

// Compute difference between two snapshots of a channel
static float meanAbsDiff(GLuint texA, GLuint texB, int res, int ch) {
    std::vector<float> a(res*res*4), b(res*res*4);
    glBindTexture(GL_TEXTURE_2D, texA);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, a.data());
    glBindTexture(GL_TEXTURE_2D, texB);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, b.data());
    float sum = 0;
    int n = 0;
    for (int i = 0; i < res*res; i++) {
        float va = a[i*4+ch], vb = b[i*4+ch];
        if (std::isnan(va) || std::isnan(vb)) continue;
        sum += std::abs(va - vb);
        n++;
    }
    return n > 0 ? sum / n : 0;
}

// Copy a texture to a new texture for snapshot comparison
static GLuint snapshotTex(GLuint src, int res) {
    std::vector<float> data(res*res*4);
    glBindTexture(GL_TEXTURE_2D, src);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, data.data());
    GLuint dst;
    glGenTextures(1, &dst);
    glBindTexture(GL_TEXTURE_2D, dst);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, res, res, 0, GL_RGBA, GL_FLOAT, data.data());
    return dst;
}

static void check(bool cond, const std::string& name, const std::string& detail) {
    if (cond) {
        log("  [PASS] " + name);
        g_pass++;
    } else {
        log("  [FAIL] " + name + " -- " + detail);
        g_fail++;
    }
}

static std::string fmt(float v) {
    char buf[32]; snprintf(buf, sizeof(buf), "%.6f", v); return buf;
}

// ── Per-layer test: checks stability, non-zero mean, range, and dynamics ──

struct LayerTest {
    const char* name;
    int layerIdx;
    struct ChannelReq {
        const char* name;
        int ch;
        float minMean;      // minimum absolute mean on active cells (>0 means required)
        float minRange;     // minimum range across cells
        float minDelta;     // minimum mean-abs-diff between tick snapshots (temporal dynamics)
    };
    ChannelReq channels[4];
    int numChannels;
};

static LayerTest LAYER_TESTS[] = {
    {"Ocean Surface", 0, {
        {"current_u", 0, 0.01f,  0.1f,  0.0001f},
        {"current_v", 1, 0.01f,  0.1f,  0.001f},
        {"wave_h",    2, 0.0f,   0.01f, 0.0f},
        {"SST",       3, 10.0f,  1.0f,  0.01f},
    }, 4},
    {"Ocean Mid", 1, {
        {"temp",     2, 0.0f,  0.1f,  0.0f},
        {"salinity", 3, 0.0f,  0.1f,  0.0f},
    }, 2},
    {"Ocean Deep", 2, {
        {"temp",     3, 0.0f,  0.01f, 0.0f},
    }, 1},
    {"Atmo Surface", 3, {
        {"wind_u",   0, 1.0f,  1.0f,  0.01f},
        {"wind_v",   1, 0.01f, 0.1f,  0.001f},
        {"humidity", 2, 0.1f,  0.1f,  0.001f},
        {"pressure", 3, 900.0f, 1.0f, 0.01f},
    }, 4},
    {"Atmo Mid", 4, {
        {"wind_u",  0, 1.0f,  1.0f,  0.0f},
        {"moisture",2, 0.01f, 0.05f, 0.0f},
        {"cloud",   3, 0.0f,  0.01f, 0.0f},
    }, 3},
    {"Atmo Upper", 5, {
        {"wind_u",   0, 1.0f,  0.1f,  0.0f},
        {"pressure", 2, 400.0f,0.1f,  0.0f},
    }, 2},
    {"Soil", 6, {
        {"moisture",  0, 0.01f,  0.01f, 0.0f},
        {"nutrients", 1, 0.01f,  0.01f, 0.0f},
    }, 2},
    {"Flora", 7, {
        {"density", 0, 0.01f, 0.05f, 0.0f},
        {"type",    1, 0.0f,  1.0f,  0.0f},
        {"health",  3, 0.01f, 0.05f, 0.0f},
    }, 3},
    {"Fauna", 8, {
        {"population", 0, 0.00005f, 0.001f, 0.0f},
    }, 1},
    {"Reef", 9, {
        {"coral",  0, 0.1f,  0.1f,  0.0f},
        {"health", 3, 0.1f,  0.1f,  0.0f},
    }, 2},
    {"Pelagic", 10, {
        {"density",  0, 0.01f, 0.1f, 0.0f},
        {"feeding",  3, 0.01f, 0.1f, 0.0f},
    }, 2},
};
static const int NUM_LAYER_TESTS = sizeof(LAYER_TESTS) / sizeof(LAYER_TESTS[0]);

int main() {
    g_log.open("island_integration_test.txt", std::ios::out | std::ios::trunc);
    log("=== Island Simulator Integration Test Suite ===\n");

    if (!glfwInit()) { log("[FATAL] GLFW"); return 1; }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(100, 100, "test", nullptr, nullptr);
    if (!win) { log("[FATAL] Window"); return 1; }
    glfwMakeContextCurrent(win);
    if (!gladLoadGL(glfwGetProcAddress)) { log("[FATAL] Glad"); return 1; }

    IslandSimulator sim;
    sim.dispatchCompute(256, 256);

    auto& layers = sim.layers();
    int res = sim.gridRes();

    // ═══ TEST: All shaders compiled ═══════════════════════════
    log("--- Shader Compilation ---");
    for (int i = 0; i < NUM_LAYERS; i++) {
        const char* names[] = {"OceanSfc","OceanMid","OceanDeep","AtmoSfc","AtmoMid","AtmoUpper",
                               "Soil","Flora","Fauna","Reef","Pelagic"};
        check(layers[i].active, std::string(names[i]) + " compiled", "shader not active");
    }

    // ═══ TEST: Terrain validity ═══════════════════════════════
    log("\n--- Terrain ---");
    Stats elev = readChannel(sim.terrainTexture(), res, 0);
    check(elev.nanCount == 0, "No NaN in terrain", "");
    check(elev.maxV > 50.0f, "Has land above 50m", "max=" + fmt(elev.maxV));
    check(elev.minV < -50.0f, "Has ocean below -50m", "min=" + fmt(elev.minV));

    // ═══ RUN PRESEED: 5000 ticks ═════════════════════════════
    log("\n--- Running 5000-tick preseed ---");
    for (int t = 0; t < 5000; t++) sim.advanceTick();
    log("  At tick " + std::to_string(sim.currentTick()));

    // Snapshot all layers at tick 5000
    std::vector<GLuint> snapshots(NUM_LAYERS);
    for (int i = 0; i < NUM_LAYERS; i++) {
        snapshots[i] = snapshotTex(layers[i].readTex(), res);
    }

    // Run 1000 more ticks
    log("  Running 1000 more ticks...");
    for (int t = 0; t < 1000; t++) sim.advanceTick();
    log("  At tick " + std::to_string(sim.currentTick()));

    // ═══ PER-LAYER TESTS ═════════════════════════════════════
    for (int lt = 0; lt < NUM_LAYER_TESTS; lt++) {
        auto& test = LAYER_TESTS[lt];
        log("\n--- " + std::string(test.name) + " ---");

        GLuint tex = layers[test.layerIdx].readTex();
        GLuint snap = snapshots[test.layerIdx];

        for (int c = 0; c < test.numChannels; c++) {
            auto& cr = test.channels[c];
            Stats s = readChannel(tex, res, cr.ch);
            std::string prefix = std::string(test.name) + "/" + cr.name;

            // No NaN
            check(s.nanCount == 0, prefix + " stable (no NaN)",
                  std::to_string(s.nanCount) + " NaN values");

            // Non-zero mean
            if (cr.minMean > 0) {
                check(std::abs(s.mean()) >= cr.minMean,
                      prefix + " non-zero mean >=" + fmt(cr.minMean),
                      "mean=" + fmt(s.mean()));
            }

            // Spatial variation
            if (cr.minRange > 0) {
                check(s.range() >= cr.minRange,
                      prefix + " spatial variation >=" + fmt(cr.minRange),
                      "range=" + fmt(s.range()));
            }

            // Temporal dynamics: values changed between tick 5000 and 6000
            if (cr.minDelta > 0) {
                float delta = meanAbsDiff(snap, tex, res, cr.ch);
                check(delta >= cr.minDelta,
                      prefix + " temporal change >=" + fmt(cr.minDelta),
                      "delta=" + fmt(delta));
            }
        }
    }

    // ═══ CROSS-LAYER COUPLING ════════════════════════════════
    log("\n--- Cross-Layer Coupling ---");
    {
        // Wind should be weaker over land than ocean (orographic blocking)
        std::vector<float> terrData(res*res*4), atmoData(res*res*4);
        glBindTexture(GL_TEXTURE_2D, sim.terrainTexture());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, terrData.data());
        glBindTexture(GL_TEXTURE_2D, layers[3].readTex());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, atmoData.data());
        float landWind = 0, oceanWind = 0;
        int landN = 0, oceanN = 0;
        for (int i = 0; i < res*res; i++) {
            float e = terrData[i*4];
            float spd = std::sqrt(atmoData[i*4]*atmoData[i*4] + atmoData[i*4+1]*atmoData[i*4+1]);
            if (e >= 0) { landWind += spd; landN++; } else { oceanWind += spd; oceanN++; }
        }
        landWind /= std::max(landN, 1); oceanWind /= std::max(oceanN, 1);
        check(oceanWind > landWind * 1.1f,
              "Wind weaker over land (orographic blocking)",
              "land=" + fmt(landWind) + " ocean=" + fmt(oceanWind));
    }
    {
        // SST should be warmer in shallow water than deep
        std::vector<float> terrData(res*res*4), oceanData(res*res*4);
        glBindTexture(GL_TEXTURE_2D, sim.terrainTexture());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, terrData.data());
        glBindTexture(GL_TEXTURE_2D, layers[0].readTex());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, oceanData.data());
        float shallowSST = 0, deepSST = 0;
        int shallowN = 0, deepN = 0;
        for (int i = 0; i < res*res; i++) {
            float e = terrData[i*4], sst = oceanData[i*4+3];
            if (sst < 1.0f) continue;
            if (e < 0 && e > -50.0f) { shallowSST += sst; shallowN++; }
            else if (e < -200.0f) { deepSST += sst; deepN++; }
        }
        shallowSST /= std::max(shallowN, 1); deepSST /= std::max(deepN, 1);
        check(shallowSST > deepSST,
              "Shallow water warmer than deep",
              "shallow=" + fmt(shallowSST) + " deep=" + fmt(deepSST));
    }

    // ═══ CLEANUP ═════════════════════════════════════════════
    for (auto t : snapshots) if (t) glDeleteTextures(1, &t);

    // ═══ SUMMARY ═════════════════════════════════════════════
    log("\n============================");
    log("Passed: " + std::to_string(g_pass) + "  Failed: " + std::to_string(g_fail));
    log(g_fail > 0 ? "[FAIL] Issues found." : "[PASS] All tests passed!");
    log("Log: island_integration_test.txt");

    glfwDestroyWindow(win);
    glfwTerminate();
    g_log.close();
    return g_fail > 0 ? 1 : 0;
}
