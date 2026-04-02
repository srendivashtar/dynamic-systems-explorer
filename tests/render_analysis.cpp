// Render Analysis: captures the 3D composite frame and analyzes pixel colors
// to diagnose blue-land and cloud-height issues.

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <string>

#include "systems/island_simulator.h"

static void log(const std::string& msg) { std::cout << msg << std::endl; }

int main() {
    if (!glfwInit()) { log("GLFW fail"); return 1; }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(100, 100, "analysis", nullptr, nullptr);
    if (!win) { log("Window fail"); return 1; }
    glfwMakeContextCurrent(win);
    if (!gladLoadGL(glfwGetProcAddress)) { log("Glad fail"); return 1; }

    IslandSimulator sim;
    int W = 512, H = 512;

    // Init and generate terrain
    sim.dispatchCompute(W, H);

    // dispatchCompute starts a preseed (500 ticks batch).
    // After first call, tick = 500. We need to reach noon.
    // Noon formula: sin(tick * 60 / 86400 * 2pi - pi/2) = 1 when tick*60/86400 = 0.5
    // => tick = 86400 / (2*60) = 720. But we started at 500, so need 220 more.
    // Actually let's just advance to a guaranteed noon:
    // tick 720 = noon of first day. Current tick after preseed batch = ~500.
    int currentTick = sim.currentTick();
    log("After first dispatchCompute, tick = " + std::to_string(currentTick));

    // Advance to next noon: find tick where (tick*60 % 86400) == 43200 (noon)
    while (true) {
        int secOfDay = (sim.currentTick() * 60) % 86400;
        if (secOfDay >= 21600 && secOfDay <= 21660) break; // 6 hours = broad daylight
        sim.advanceTick();
        if (sim.currentTick() > currentTick + 2000) break; // safety limit
    }
    log("Advanced to tick " + std::to_string(sim.currentTick()) +
        " (hour of day: " + std::to_string((sim.currentTick() * 60 % 86400) / 3600) + ")");

    // Finish preseed and render composite
    // dispatchCompute may still be in preseed mode — keep calling until display tex exists
    for (int attempt = 0; attempt < 100; attempt++) {
        sim.dispatchCompute(W, H);
        if (sim.getTexture() != 0) break;
    }

    // Read back display texture
    GLuint tex = sim.getTexture();
    if (!tex) { log("No display texture!"); return 1; }

    std::vector<float> pixels(W * H * 4);
    glBindTexture(GL_TEXTURE_2D, tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, pixels.data());

    // Also read terrain to know what's land vs water
    std::vector<float> terrainPx(sim.gridRes() * sim.gridRes() * 4);
    glBindTexture(GL_TEXTURE_2D, sim.terrainTexture());
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, terrainPx.data());

    // Analyze the display image
    log("=== RENDER ANALYSIS ===\n");

    // Count pixel color categories
    int bluePixels = 0, greenPixels = 0, brownPixels = 0, whitePixels = 0;
    int greyPixels = 0, darkPixels = 0, otherPixels = 0, totalPixels = W * H;

    // Track land cells in terrain
    int landCells = 0, oceanCells = 0;
    int res = sim.gridRes();
    for (int i = 0; i < res * res; i++) {
        if (terrainPx[i * 4] >= 0) landCells++; else oceanCells++;
    }
    float landPct = 100.0f * landCells / (res * res);
    log("Terrain: " + std::to_string(landPct) + "% land, " + std::to_string(100 - landPct) + "% ocean\n");

    // Analyze display pixels
    float avgR = 0, avgG = 0, avgB = 0;
    // Sample 10 specific pixels from different regions
    struct Sample { int x, y; std::string label; };
    std::vector<Sample> samples = {
        {W/2, H/2, "center"},
        {W/4, H/2, "left"},
        {3*W/4, H/2, "right"},
        {W/2, H/4, "top"},
        {W/2, 3*H/4, "bottom"},
        {W/2, H/2-10, "near-center-up"},
        {W/2+10, H/2, "near-center-right"},
        {10, 10, "corner-TL"},
        {W-10, H-10, "corner-BR"},
        {W/2, 10, "top-edge"},
    };

    log("--- Sample pixels (RGBA) ---");
    for (auto& s : samples) {
        int idx = (s.y * W + s.x) * 4;
        float r = pixels[idx], g = pixels[idx+1], b = pixels[idx+2], a = pixels[idx+3];
        char buf[128];
        snprintf(buf, sizeof(buf), "  [%3d,%3d] %-20s R=%.3f G=%.3f B=%.3f A=%.3f", s.x, s.y, s.label.c_str(), r, g, b, a);

        // Classify
        std::string cls;
        if (r < 0.05 && g < 0.05 && b < 0.05) cls = "BLACK";
        else if (b > r * 1.3 && b > g * 1.1 && b > 0.1) cls = "BLUE";
        else if (g > r * 1.05 && g > b * 1.05 && g > 0.1) cls = "GREEN";  // more permissive
        else if (r > g * 1.1 && r > b * 1.1 && r > 0.1) cls = "RED/BROWN";
        else if (r > 0.6 && g > 0.6 && b > 0.6) cls = "WHITE";
        else if (std::abs(r-g) < 0.1 && std::abs(g-b) < 0.1 && r > 0.05) cls = "GREY";
        else cls = "MIXED";

        log(std::string(buf) + "  [" + cls + "]");
    }

    // Overall color distribution
    for (int i = 0; i < totalPixels; i++) {
        float r = pixels[i*4], g = pixels[i*4+1], b = pixels[i*4+2];
        avgR += r; avgG += g; avgB += b;

        if (r < 0.05 && g < 0.05 && b < 0.05) darkPixels++;
        else if (b > r * 1.3 && b > g * 1.1 && b > 0.1) bluePixels++;
        else if (g > r * 1.05 && g > b * 1.05 && g > 0.1) greenPixels++;
        else if (r > g * 1.1 && r > b * 1.1 && r > 0.1) brownPixels++;
        else if (r > 0.6 && g > 0.6 && b > 0.6) whitePixels++;
        else if (std::abs(r-g) < 0.1 && std::abs(g-b) < 0.1 && r > 0.05) greyPixels++;
        else otherPixels++;
    }

    avgR /= totalPixels; avgG /= totalPixels; avgB /= totalPixels;

    log("\n--- Color distribution ---");
    log("  Blue:   " + std::to_string(100.0f * bluePixels / totalPixels) + "%");
    log("  Green:  " + std::to_string(100.0f * greenPixels / totalPixels) + "%");
    log("  Brown:  " + std::to_string(100.0f * brownPixels / totalPixels) + "%");
    log("  White:  " + std::to_string(100.0f * whitePixels / totalPixels) + "%");
    log("  Grey:   " + std::to_string(100.0f * greyPixels / totalPixels) + "%");
    log("  Dark:   " + std::to_string(100.0f * darkPixels / totalPixels) + "%");
    log("  Other:  " + std::to_string(100.0f * otherPixels / totalPixels) + "%");
    log("  Avg color: R=" + std::to_string(avgR) + " G=" + std::to_string(avgG) + " B=" + std::to_string(avgB));

    // Check: how much of the terrain that SHOULD be green is actually blue?
    log("\n--- Land color analysis ---");
    // The 3D view maps terrain to screen via ray march, so we can't directly
    // correlate terrain cells to pixels. Instead, sample the center area where
    // the island should be and check what colors appear.
    int centerBlue = 0, centerGreen = 0, centerTotal = 0;
    int cx = W/2, cy = H/2, radius = W/6;
    for (int y = cy - radius; y < cy + radius; y++) {
        for (int x = cx - radius; x < cx + radius; x++) {
            if (x < 0 || x >= W || y < 0 || y >= H) continue;
            int idx = (y * W + x) * 4;
            float r = pixels[idx], g = pixels[idx+1], b = pixels[idx+2];
            centerTotal++;
            if (b > r * 1.5 && b > g * 1.2) centerBlue++;
            if (g > r * 1.2 && g > b * 1.2) centerGreen++;
        }
    }
    log("  Center region (" + std::to_string(radius*2) + "x" + std::to_string(radius*2) + " pixels around center):");
    log("    Blue:  " + std::to_string(100.0f * centerBlue / std::max(centerTotal, 1)) + "%");
    log("    Green: " + std::to_string(100.0f * centerGreen / std::max(centerTotal, 1)) + "%");

    // Check cloud heights by looking at ray march: sample worldHeight at center
    log("\n--- Terrain height analysis ---");
    float centerElev = terrainPx[(res/2 * res + res/2) * 4];
    float maxElev = -1e10;
    for (int i = 0; i < res*res; i++) maxElev = std::max(maxElev, terrainPx[i*4]);
    log("  Center elevation: " + std::to_string(centerElev) + " m");
    log("  Max elevation: " + std::to_string(maxElev) + " m");
    log("  World height at peak: " + std::to_string(maxElev / 20000.0f * 0.15f * 30.0f) + " units");
    log("  Low cloud base: " + std::to_string(50.0f / 20000.0f * 0.15f * 30.0f) + " units (50m)");
    log("  Mid cloud base: " + std::to_string(400.0f / 20000.0f * 0.15f * 30.0f) + " units (400m)");

    // Diagnose
    log("\n--- DIAGNOSIS ---");
    if (centerBlue > centerGreen * 2) {
        log("  [PROBLEM] Center region is mostly blue — land is rendering as water!");
        log("  Possible causes:");
        log("    - Ray march hitWater triggers for land cells");
        log("    - elev < 0 check failing for low-elevation land");
        log("    - edgeBlend forcing deep water over land");
    } else if (centerGreen > centerBlue) {
        log("  [OK] Center region has more green than blue — land is visible");
    } else {
        log("  [MIXED] Center region is neither clearly green nor blue");
    }

    float cloudBaseWorld = 50.0f / 20000.0f * 0.15f * 30.0f;
    float peakWorld = maxElev / 20000.0f * 0.15f * 30.0f;
    if (cloudBaseWorld > peakWorld * 0.8) {
        log("  [PROBLEM] Low cloud base (" + std::to_string(cloudBaseWorld) +
            ") is near/above peak (" + std::to_string(peakWorld) + ") — clouds too high!");
    } else {
        log("  [OK] Low clouds (" + std::to_string(cloudBaseWorld) +
            ") below peak (" + std::to_string(peakWorld) + ")");
    }

    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}
