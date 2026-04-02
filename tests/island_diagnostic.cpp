// Island Simulator Diagnostic Test
// Runs the simulation for N ticks and reads back each layer's texture
// to verify non-zero activity and report value ranges.

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <algorithm>
#include <string>

#include "systems/island_simulator.h"

static std::ofstream g_log;

static void log(const std::string& msg) {
    std::cout << msg << std::endl;
    if (g_log.is_open()) { g_log << msg << std::endl; g_log.flush(); }
}

struct ChannelStats {
    float minVal = 1e30f, maxVal = -1e30f, sum = 0;
    int count = 0, nonZero = 0, nanCount = 0, infCount = 0;

    void add(float v) {
        if (std::isnan(v)) { nanCount++; return; }
        if (std::isinf(v)) { infCount++; return; }
        minVal = std::min(minVal, v);
        maxVal = std::max(maxVal, v);
        sum += v;
        count++;
        if (std::abs(v) > 1e-10f) nonZero++;
    }

    float mean() const { return count > 0 ? sum / count : 0; }
    float range() const { return maxVal - minVal; }
    float nonZeroPct() const { return count > 0 ? 100.0f * nonZero / count : 0; }
    bool alive() const { return nonZero > 0 && range() > 1e-8f; }
    bool hasNaN() const { return nanCount > 0; }
    bool hasInf() const { return infCount > 0; }
};

static void readbackTexture(GLuint tex, int res, std::vector<float>& data) {
    data.resize(res * res * 4);
    glBindTexture(GL_TEXTURE_2D, tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, data.data());
}

static void analyzeAndPrint(const std::string& name, GLuint tex, int res,
                            const char* c0, const char* c1, const char* c2, const char* c3) {
    std::vector<float> data;
    readbackTexture(tex, res, data);

    const char* chNames[] = {c0, c1, c2, c3};
    ChannelStats stats[4];

    for (int i = 0; i < res * res; i++) {
        for (int c = 0; c < 4; c++) {
            stats[c].add(data[i * 4 + c]);
        }
    }

    log("  " + name + ":");
    bool anyAlive = false;
    bool anyBad = false;
    for (int c = 0; c < 4; c++) {
        auto& s = stats[c];
        std::string status;
        if (s.hasNaN()) status = "[NaN!]  ";
        else if (s.hasInf()) status = "[Inf!]  ";
        else if (s.alive()) { status = "[ACTIVE]"; anyAlive = true; }
        else status = "[DEAD]  ";

        if (s.hasNaN() || s.hasInf()) anyBad = true;

        char buf[300];
        snprintf(buf, sizeof(buf),
            "    %s %-14s min=%-12.4f max=%-12.4f mean=%-12.4f range=%-10.4f nz=%.0f%%",
            status.c_str(), chNames[c], s.minVal, s.maxVal, s.mean(), s.range(), s.nonZeroPct());
        if (s.hasNaN()) snprintf(buf + strlen(buf), 50, " NaN=%d", s.nanCount);
        if (s.hasInf()) snprintf(buf + strlen(buf), 50, " Inf=%d", s.infCount);
        log(buf);
    }

    if (anyBad) log("    >>> WARNING: NaN or Inf detected! Simulation is unstable.");
    if (!anyAlive) log("    >>> DEAD: No channel has meaningful variation.");
}

int main() {
    g_log.open("island_diagnostic.txt", std::ios::out | std::ios::trunc);
    log("=== Island Simulator Layer Diagnostic ===\n");

    if (!glfwInit()) { log("[FAIL] GLFW init"); return 1; }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    GLFWwindow* win = glfwCreateWindow(100, 100, "diag", nullptr, nullptr);
    if (!win) { log("[FAIL] Window"); glfwTerminate(); return 1; }
    glfwMakeContextCurrent(win);
    if (!gladLoadGL(glfwGetProcAddress)) { log("[FAIL] Glad"); return 1; }
    log("[OK] OpenGL 4.3 ready\n");

    // Create simulator — first dispatchCompute triggers setup
    IslandSimulator sim;
    sim.dispatchCompute(256, 256); // smaller res for speed

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        log("[WARN] GL error after setup: " + std::to_string(err));
    }

    // Check terrain
    log("--- TERRAIN (tick 0) ---");
    analyzeAndPrint("Terrain", sim.terrainTexture(), sim.gridRes(),
                    "elevation", "soil_type", "slope", "coast_dist");

    // Run increasing tick counts
    int checkpoints[] = {1, 10, 50, 100, 500};
    int prevTick = 0;

    for (int target : checkpoints) {
        int toRun = target - prevTick;
        for (int i = 0; i < toRun; i++) {
            sim.advanceTick();
        }
        prevTick = target;

        // Force composite so display tex is updated
        sim.dispatchCompute(256, 256);

        log("\n--- AFTER " + std::to_string(target) + " TICKS ---");

        auto& layers = sim.layers();
        int res = sim.gridRes();

        // Ocean layers
        analyzeAndPrint("Ocean Surface", layers[0].readTex(), res,
                        "vel_u", "vel_v", "wave_h", "SST");
        analyzeAndPrint("Ocean Mid", layers[1].readTex(), res,
                        "vel_u", "vel_v", "temp", "salinity");
        analyzeAndPrint("Ocean Deep", layers[2].readTex(), res,
                        "vel_u", "vel_v", "sediment", "temp");

        // Atmo layers
        analyzeAndPrint("Atmo Surface", layers[3].readTex(), res,
                        "wind_u", "wind_v", "humidity", "pressure");
        analyzeAndPrint("Atmo Mid", layers[4].readTex(), res,
                        "wind_u", "wind_v", "moisture", "cloud");
        analyzeAndPrint("Atmo Upper", layers[5].readTex(), res,
                        "wind_u", "wind_v", "pressure", "temp");

        // Terrestrial (only meaningful at higher tick counts)
        if (target >= 50) {
            analyzeAndPrint("Soil", layers[6].readTex(), res,
                            "moisture", "nutrients", "erosion", "sediment");
            analyzeAndPrint("Flora", layers[7].readTex(), res,
                            "density", "type", "canopy", "health");
            analyzeAndPrint("Fauna", layers[8].readTex(), res,
                            "population", "species", "migration", "stress");
        }

        // Marine ecology
        if (target >= 100) {
            analyzeAndPrint("Reef", layers[9].readTex(), res,
                            "coral", "algae", "inverts", "health");
            analyzeAndPrint("Pelagic", layers[10].readTex(), res,
                            "density", "species", "migration", "feeding");
        }
    }

    // Summary
    log("\n=== SUMMARY ===");
    auto& layers = sim.layers();
    int res = sim.gridRes();
    int alive = 0, dead = 0;

    const char* layerNames[] = {
        "Ocean Surface", "Ocean Mid", "Ocean Deep",
        "Atmo Surface", "Atmo Mid", "Atmo Upper",
        "Soil", "Flora", "Fauna", "Reef", "Pelagic"
    };

    for (int i = 0; i < NUM_LAYERS; i++) {
        std::vector<float> data;
        readbackTexture(layers[i].readTex(), res, data);
        bool hasActivity = false;
        for (int j = 0; j < res * res * 4; j++) {
            if (std::abs(data[j]) > 1e-10f) { hasActivity = true; break; }
        }
        std::string status = hasActivity ? "[PASS]" : "[FAIL]";
        if (hasActivity) alive++; else dead++;
        log("  " + std::string(status) + " " + layerNames[i] +
            (layers[i].active ? " (shader active)" : " (shader NOT active)"));
    }

    log("\nAlive: " + std::to_string(alive) + "/" + std::to_string(NUM_LAYERS) +
        "  Dead: " + std::to_string(dead) + "/" + std::to_string(NUM_LAYERS));

    if (dead > 0) {
        log("\n[FAIL] Some layers have no activity after 500 ticks.");
    } else {
        log("\n[PASS] All layers show activity!");
    }

    log("\nLog saved to island_diagnostic.txt");

    glfwDestroyWindow(win);
    glfwTerminate();
    g_log.close();
    return dead > 0 ? 1 : 0;
}
