// Screenshot All Systems: renders each simulator and saves PNG screenshots
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <string>
#include <vector>
#include <memory>
#include <cstring>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "systems/system.h"
#include "systems/lorenz.h"
#include "systems/pendulum_phase_space.h"
#include "systems/complex_fractal.h"
#include "systems/island_simulator.h"
#include "systems/medieval_economy.h"
#include "systems/bee_colony.h"

static void saveScreenshot(GLuint tex, int W, int H, const std::string& filename) {
    std::vector<float> floatPixels(W * H * 4);
    glBindTexture(GL_TEXTURE_2D, tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, floatPixels.data());

    // Convert float RGBA to uint8 RGBA and flip vertically
    std::vector<unsigned char> pixels(W * H * 4);
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int srcIdx = (y * W + x) * 4;
            int dstIdx = ((H - 1 - y) * W + x) * 4; // flip Y
            for (int c = 0; c < 4; c++) {
                float v = floatPixels[srcIdx + c];
                pixels[dstIdx + c] = (unsigned char)(std::max(0.0f, std::min(1.0f, v)) * 255.0f);
            }
        }
    }

    stbi_write_png(filename.c_str(), W, H, 4, pixels.data(), W * 4);
    std::cout << "  Saved: " << filename << " (" << W << "x" << H << ")\n";
}

int main() {
    std::cout << "=== Screenshot All Systems ===\n\n";

    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(100, 100, "screenshot", nullptr, nullptr);
    if (!win) return 1;
    glfwMakeContextCurrent(win);
    if (!gladLoadGL(glfwGetProcAddress)) return 1;

    int W = 1024, H = 768;

    struct ScreenshotJob {
        const char* name;
        const char* filename;
        std::function<std::unique_ptr<DynamicSystem>()> create;
        int preseedFrames;
        int simTicks;
    };

    ScreenshotJob jobs[] = {
        {"Complex Fractal (Mandelbrot)", "screenshots/fractal_mandelbrot.png",
         []{ return std::make_unique<ComplexFractal>(); }, 1, 0},

        {"Pendulum Phase Space (N=2, Flip Time)", "screenshots/pendulum_phase_space.png",
         []{ return std::make_unique<PendulumPhaseSpace>(); }, 1, 0},

        {"Island Simulator (Terrain)", "screenshots/island_terrain.png",
         []{ return std::make_unique<IslandSimulator>(); }, 50, 500},

        {"Medieval Economy (Terrain)", "screenshots/medieval_terrain.png",
         []{ return std::make_unique<MedievalEconomy>(); }, 100, 1000},

        {"Bee Colony (Hive Overview)", "screenshots/bee_colony_hive.png",
         []{ return std::make_unique<BeeColony>(); }, 20, 200},
    };

    // Create screenshots directory
    system("mkdir screenshots 2>nul");

    for (auto& job : jobs) {
        std::cout << "--- " << job.name << " ---\n";

        auto sys = job.create();

        // First dispatch (setup)
        sys->dispatchCompute(W, H);

        // Preseed
        for (int i = 0; i < job.preseedFrames; i++) {
            sys->dispatchCompute(W, H);
        }

        // Sim ticks
        for (int i = 0; i < job.simTicks; i++) {
            sys->step(0.01);
        }

        // Final render
        sys->dispatchCompute(W, H);

        GLuint tex = sys->getTexture();
        if (tex) {
            saveScreenshot(tex, W, H, job.filename);
        } else {
            std::cout << "  [WARN] No display texture for " << job.name << "\n";
        }

        std::cout << "\n";
    }

    std::cout << "=== All screenshots saved to screenshots/ ===\n";

    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}
