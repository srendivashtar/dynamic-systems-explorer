// Medieval Economy crash diagnostic and integration test
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <string>
#include "systems/medieval_economy.h"

static int g_pass = 0, g_fail = 0;
static void log(const std::string& msg) { std::cout << msg << std::endl; }
static void check(bool cond, const std::string& name, const std::string& detail = "") {
    if (cond) { log("  [PASS] " + name); g_pass++; }
    else { log("  [FAIL] " + name + (detail.empty() ? "" : " -- " + detail)); g_fail++; }
}

int main() {
    log("=== Medieval Economy Test ===\n");

    if (!glfwInit()) { log("[FATAL] GLFW"); return 1; }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(100, 100, "test", nullptr, nullptr);
    if (!win) { log("[FATAL] Window"); return 1; }
    glfwMakeContextCurrent(win);
    if (!gladLoadGL(glfwGetProcAddress)) { log("[FATAL] Glad"); return 1; }

    log("--- Step 1: Construct MedievalEconomy ---");
    MedievalEconomy* sim = nullptr;
    try {
        sim = new MedievalEconomy();
        check(true, "Constructor succeeded");
    } catch (const std::exception& e) {
        check(false, "Constructor", e.what());
        return 1;
    } catch (...) {
        check(false, "Constructor", "unknown exception");
        return 1;
    }

    log("\n--- Step 2: First dispatchCompute (triggers terrain gen + shader compile) ---");
    GLenum err = glGetError(); // drain
    try {
        sim->dispatchCompute(256, 256);
        err = glGetError();
        check(err == GL_NO_ERROR, "dispatchCompute(256,256) no GL error",
              "GL error: " + std::to_string(err));
    } catch (const std::exception& e) {
        check(false, "dispatchCompute", e.what());
    } catch (...) {
        check(false, "dispatchCompute", "unknown exception");
    }

    log("\n--- Step 3: Check display texture ---");
    GLuint tex = sim->getTexture();
    // May be 0 if preseed is still running
    log("  Display texture: " + std::to_string(tex));

    log("\n--- Step 4: Run preseed to completion ---");
    for (int i = 0; i < 100; i++) {
        try {
            sim->dispatchCompute(256, 256);
        } catch (...) {
            check(false, "dispatchCompute during preseed, iteration " + std::to_string(i));
            break;
        }
        tex = sim->getTexture();
        if (tex != 0 && !sim->isPlaying()) break;
    }
    check(tex != 0, "Display texture exists after preseed", "tex=" + std::to_string(tex));

    log("\n--- Step 5: Check settlements ---");
    check(!sim->settlements().empty(), "Settlements placed",
          "count=" + std::to_string(sim->settlements().size()));
    if (!sim->settlements().empty()) {
        check(sim->settlements().size() > 50, "At least 50 settlements",
              "count=" + std::to_string(sim->settlements().size()));

        // Check settlement data is reasonable
        int totalPop = 0;
        bool anyNaN = false;
        for (auto& s : sim->settlements()) {
            totalPop += s.population;
            for (int g = 0; g < 12; g++) {
                if (std::isnan(s.goods[g]) || std::isinf(s.goods[g])) anyNaN = true;
                if (std::isnan(s.prices[g]) || std::isinf(s.prices[g])) anyNaN = true;
            }
            if (std::isnan(s.money) || std::isinf(s.money)) anyNaN = true;
        }
        check(!anyNaN, "No NaN/Inf in settlement data");
        check(totalPop > 100, "Total population > 100", "pop=" + std::to_string(totalPop));
    }

    log("\n--- Step 6: Advance 365 ticks (1 year) ---");
    try {
        for (int i = 0; i < 365; i++) {
            sim->advanceTick();
        }
        check(true, "365 ticks completed");
    } catch (const std::exception& e) {
        check(false, "365 ticks", e.what());
    } catch (...) {
        check(false, "365 ticks", "unknown exception");
    }

    log("\n--- Step 7: Post-simulation checks ---");
    {
        int totalPop = 0;
        bool anyNaN = false;
        for (auto& s : sim->settlements()) {
            totalPop += s.population;
            for (int g = 0; g < 12; g++) {
                if (std::isnan(s.goods[g]) || std::isinf(s.goods[g])) anyNaN = true;
            }
        }
        check(!anyNaN, "No NaN after 1 year");
        check(totalPop > 50, "Population survived 1 year", "pop=" + std::to_string(totalPop));
    }

    log("\n--- Step 8: Render after simulation ---");
    try {
        sim->dispatchCompute(256, 256);
        err = glGetError();
        check(err == GL_NO_ERROR, "Post-sim render no GL error",
              "GL error: " + std::to_string(err));
    } catch (...) {
        check(false, "Post-sim render crashed");
    }

    delete sim;

    log("\n============================");
    log("Passed: " + std::to_string(g_pass) + "  Failed: " + std::to_string(g_fail));
    log(g_fail > 0 ? "[FAIL] Issues found." : "[PASS] All tests passed!");

    glfwDestroyWindow(win);
    glfwTerminate();
    return g_fail > 0 ? 1 : 0;
}
