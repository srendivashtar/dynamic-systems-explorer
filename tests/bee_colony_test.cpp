// Bee Colony basic integration test
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <string>
#include "systems/bee_colony.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const std::string& n, const std::string& d = "") {
    if (c) { std::cout << "  [PASS] " << n << "\n"; g_pass++; }
    else { std::cout << "  [FAIL] " << n << (d.empty()?"":(" -- "+d)) << "\n"; g_fail++; }
}

int main() {
    std::cout << "=== Bee Colony Test ===\n\n";
    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(100, 100, "test", nullptr, nullptr);
    if (!win) return 1;
    glfwMakeContextCurrent(win);
    if (!gladLoadGL(glfwGetProcAddress)) return 1;

    BeeColony sim;
    check(true, "Constructor");

    sim.dispatchCompute(256, 256);
    check(glGetError() == GL_NO_ERROR, "First dispatchCompute");

    // Run preseed to completion
    for (int i = 0; i < 50; i++) {
        sim.dispatchCompute(256, 256);
        if (sim.getTexture() != 0 && !sim.isPlaying()) break;
    }
    check(sim.getTexture() != 0, "Display texture exists");

    // Advance 100 ticks
    for (int i = 0; i < 100; i++) sim.advanceTick();
    check(true, "100 ticks completed");

    sim.dispatchCompute(256, 256);
    check(glGetError() == GL_NO_ERROR, "Post-sim render");

    std::cout << "\n============================\n";
    std::cout << "Passed: " << g_pass << "  Failed: " << g_fail << "\n";
    std::cout << (g_fail > 0 ? "[FAIL]" : "[PASS]") << " All tests " << (g_fail > 0 ? "had issues." : "passed!") << "\n";

    glfwDestroyWindow(win);
    glfwTerminate();
    return g_fail > 0 ? 1 : 0;
}
