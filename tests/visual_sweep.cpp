// Visual Sweep: renders the island across multiple seeds, viewpoints, and times of day.
// Outputs per-render color analysis and identifies the weakest visual element.

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <string>
#include <algorithm>

#include "systems/island_simulator.h"

static std::ofstream g_log;
static void log(const std::string& msg) {
    std::cout << msg << std::endl;
    if (g_log.is_open()) { g_log << msg << std::endl; g_log.flush(); }
}

struct RenderStats {
    std::string label;
    float avgR, avgG, avgB;
    float contrast; // stddev of luminance
    float greenPct, bluePct, brownPct, whitePct, darkPct;
    float saturation; // average color saturation
};

static RenderStats analyzeRender(GLuint tex, int W, int H, const std::string& label) {
    std::vector<float> px(W * H * 4);
    glBindTexture(GL_TEXTURE_2D, tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, px.data());

    RenderStats s;
    s.label = label;
    s.avgR = s.avgG = s.avgB = 0;
    s.greenPct = s.bluePct = s.brownPct = s.whitePct = s.darkPct = 0;
    s.contrast = 0; s.saturation = 0;

    int n = W * H;
    std::vector<float> luminances(n);

    for (int i = 0; i < n; i++) {
        float r = px[i*4], g = px[i*4+1], b = px[i*4+2];
        s.avgR += r; s.avgG += g; s.avgB += b;
        float lum = 0.299f * r + 0.587f * g + 0.114f * b;
        luminances[i] = lum;

        float maxC = std::max({r, g, b});
        float minC = std::min({r, g, b});
        float sat = (maxC > 0.01f) ? (maxC - minC) / maxC : 0;
        s.saturation += sat;

        if (r < 0.05f && g < 0.05f && b < 0.05f) s.darkPct++;
        else if (b > r * 1.3f && b > g * 1.1f && b > 0.1f) s.bluePct++;
        else if (g > r * 1.05f && g > b * 1.05f && g > 0.1f) s.greenPct++;
        else if (r > g * 1.1f && r > b * 1.1f && r > 0.1f) s.brownPct++;
        else if (r > 0.6f && g > 0.6f && b > 0.6f) s.whitePct++;
    }

    s.avgR /= n; s.avgG /= n; s.avgB /= n; s.saturation /= n;
    s.bluePct = 100.0f * s.bluePct / n;
    s.greenPct = 100.0f * s.greenPct / n;
    s.brownPct = 100.0f * s.brownPct / n;
    s.whitePct = 100.0f * s.whitePct / n;
    s.darkPct = 100.0f * s.darkPct / n;

    float lumMean = 0;
    for (float l : luminances) lumMean += l;
    lumMean /= n;
    for (float l : luminances) s.contrast += (l - lumMean) * (l - lumMean);
    s.contrast = std::sqrt(s.contrast / n);

    return s;
}

static void printStats(const RenderStats& s) {
    char buf[256];
    snprintf(buf, sizeof(buf),
        "  %-35s avgRGB=(%.3f,%.3f,%.3f) contrast=%.3f sat=%.3f  green=%.1f%% blue=%.1f%% brown=%.1f%% white=%.1f%% dark=%.1f%%",
        s.label.c_str(), s.avgR, s.avgG, s.avgB, s.contrast, s.saturation,
        s.greenPct, s.bluePct, s.brownPct, s.whitePct, s.darkPct);
    log(buf);
}

int main() {
    g_log.open("visual_sweep.txt", std::ios::out | std::ios::trunc);
    log("=== Visual Sweep Analysis ===\n");

    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(100, 100, "sweep", nullptr, nullptr);
    if (!win) return 1;
    glfwMakeContextCurrent(win);
    if (!gladLoadGL(glfwGetProcAddress)) return 1;

    int W = 512, H = 512;
    int seeds[] = {42, 100, 777};
    float orbits[] = {0, 90, 180, 270};
    float tilts[] = {45, 75};
    // Times: dawn=360, noon=720, dusk=1080, night=0 (ticks within day)
    struct TimeOfDay { const char* name; int tickInDay; };
    TimeOfDay times[] = {{"dawn", 360}, {"noon", 720}, {"dusk", 1080}, {"night", 0}};

    std::vector<RenderStats> allStats;

    for (int seed : seeds) {
        log("--- Seed " + std::to_string(seed) + " ---");

        // Create simulator with this seed
        IslandSimulator sim;
        sim.setParam("seed", (double)seed);
        sim.dispatchCompute(W, H); // triggers terrain gen + preseed start

        // Finish preseed
        for (int i = 0; i < 50; i++) {
            sim.dispatchCompute(W, H);
            if (sim.getTexture() != 0 && !sim.isPlaying() && sim.currentTick() > 100) break;
        }

        // Run 500 more ticks for simulation data
        for (int i = 0; i < 500; i++) sim.advanceTick();

        for (auto& tod : times) {
            // Advance to target time of day
            int targetSec = tod.tickInDay * 60;
            while (true) {
                int secOfDay = (sim.currentTick() * 60) % 86400;
                if (std::abs(secOfDay - targetSec) < 120) break;
                sim.advanceTick();
                if (sim.currentTick() > 20000) break;
            }

            for (float orbit : orbits) {
                for (float tilt : tilts) {
                    sim.setCameraOrbit(orbit);
                    sim.setCameraTilt(tilt);
                    sim.setCameraDist(0.8f);
                    sim.dispatchCompute(W, H);
                    GLuint tex = sim.getTexture();
                    if (!tex) continue;

                    std::string label = "seed=" + std::to_string(seed) +
                        " " + tod.name +
                        " orbit=" + std::to_string((int)orbit) +
                        " tilt=" + std::to_string((int)tilt);

                    RenderStats stats = analyzeRender(tex, W, H, label);
                    allStats.push_back(stats);
                    printStats(stats);
                }
            }
        }
    }

    // ── AGGREGATE ANALYSIS ──────────────────────────────────
    log("\n=== AGGREGATE ANALYSIS ===");

    float totalGreen = 0, totalBlue = 0, totalBrown = 0, totalDark = 0;
    float totalContrast = 0, totalSat = 0;
    int count = (int)allStats.size();

    for (auto& s : allStats) {
        totalGreen += s.greenPct;
        totalBlue += s.bluePct;
        totalBrown += s.brownPct;
        totalDark += s.darkPct;
        totalContrast += s.contrast;
        totalSat += s.saturation;
    }

    if (count > 0) {
        log("  Avg green:    " + std::to_string(totalGreen / count) + "%");
        log("  Avg blue:     " + std::to_string(totalBlue / count) + "%");
        log("  Avg brown:    " + std::to_string(totalBrown / count) + "%");
        log("  Avg dark:     " + std::to_string(totalDark / count) + "%");
        log("  Avg contrast: " + std::to_string(totalContrast / count));
        log("  Avg saturation: " + std::to_string(totalSat / count));
    }

    // Identify weakest element
    log("\n=== IMPROVEMENT SUGGESTIONS ===");

    float avgGreen = count > 0 ? totalGreen / count : 0;
    float avgBlue = count > 0 ? totalBlue / count : 0;
    float avgContrast = count > 0 ? totalContrast / count : 0;
    float avgSat = count > 0 ? totalSat / count : 0;

    if (avgGreen < 5.0f) {
        log("  [PRIORITY] Green coverage too low (" + std::to_string(avgGreen) + "%) — vegetation not visible enough");
        log("    → Increase flora color saturation, raise green channel in vegColor");
    }
    if (avgBlue > 50.0f) {
        log("  [PRIORITY] Too much blue (" + std::to_string(avgBlue) + "%) — ocean/sky dominating");
        log("    → Camera closer to island, or larger island radius");
    }
    if (avgContrast < 0.08f) {
        log("  [PRIORITY] Low contrast (" + std::to_string(avgContrast) + ") — image looks flat");
        log("    → Increase hillshade strength, sharpen lighting");
    }
    if (avgSat < 0.1f) {
        log("  [PRIORITY] Low saturation (" + std::to_string(avgSat) + ") — colors washed out");
        log("    → Boost color vibrance in post-processing, reduce grey fog/haze");
    }
    if (totalDark / count > 30.0f) {
        log("  [PRIORITY] Too many dark pixels (" + std::to_string(totalDark/count) + "%) — night too dark or shadows too deep");
        log("    → Increase ambient light, brighten moonlight, reduce shadow intensity");
    }

    log("\nSweep saved to visual_sweep.txt");
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}
