// Generate varied fractal and pendulum phase space screenshots
// by changing parameters, zoom, center, and formulas.

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <string>
#include <vector>
#include <memory>
#include <cstring>
#include <cmath>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "systems/complex_fractal.h"
#include "systems/pendulum_phase_space.h"

static void saveScreenshot(GLuint tex, int W, int H, const std::string& filename) {
    std::vector<float> fp(W * H * 4);
    glBindTexture(GL_TEXTURE_2D, tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, fp.data());
    std::vector<unsigned char> px(W * H * 4);
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int si = (y * W + x) * 4;
            int di = ((H - 1 - y) * W + x) * 4;
            for (int c = 0; c < 4; c++)
                px[di + c] = (unsigned char)(std::max(0.0f, std::min(1.0f, fp[si + c])) * 255.0f);
        }
    }
    stbi_write_png(filename.c_str(), W, H, 4, px.data(), W * 4);
    std::cout << "  Saved: " << filename << "\n";
}

int main() {
    std::cout << "=== Varied Screenshots ===\n\n";

    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(100, 100, "ss", nullptr, nullptr);
    if (!win) return 1;
    glfwMakeContextCurrent(win);
    if (!gladLoadGL(glfwGetProcAddress)) return 1;

    int W = 1024, H = 768;
    system("mkdir screenshots 2>nul");

    // ═══ FRACTALS ═════════════════════════════════════════════
    std::cout << "--- Fractals ---\n";

    struct FractalShot {
        const char* name;
        const char* filename;
        int formulaIdx;      // 0=Multibrot, 1=Burning Ship, 2=Tricorn, 3=Phoenix, 4=Nova, 5=Collatz, 6=Lyapunov
        double centerX, centerY, zoom;
        // extra params: re_n, im_n (for formulas that use them)
        double reN, imN;
    };

    FractalShot fractalShots[] = {
        // Deep zoom into Mandelbrot seahorse valley
        {"Mandelbrot Seahorse Valley", "screenshots/fractal_seahorse.png",
         0, -0.745, 0.186, 200.0, 2.0, 0.0},

        // Burning Ship upside down
        {"Burning Ship", "screenshots/fractal_burning_ship.png",
         1, -0.5, -0.5, 1.5, 2.0, 0.0},

        // Tricorn (Mandelbar)
        {"Tricorn", "screenshots/fractal_tricorn.png",
         2, -0.3, 0.0, 1.2, 2.0, 0.0},

        // Multibrot with n=3 (cubic Mandelbrot)
        {"Cubic Mandelbrot (n=3)", "screenshots/fractal_cubic.png",
         0, 0.0, 0.0, 1.0, 3.0, 0.0},

        // Phoenix fractal
        {"Phoenix", "screenshots/fractal_phoenix.png",
         3, -0.5, 0.0, 1.0, 2.0, 0.0},

        // Nova fractal (Newton's method)
        {"Nova (Newton)", "screenshots/fractal_nova.png",
         4, 0.0, 0.0, 1.5, 3.0, 0.0},

        // Multibrot with complex exponent n=2+0.5i (spiral distortion)
        {"Spiral Multibrot (n=2+0.5i)", "screenshots/fractal_spiral.png",
         0, -0.5, 0.0, 1.0, 2.0, 0.5},

        // Collatz fractal
        {"Collatz", "screenshots/fractal_collatz.png",
         5, -0.5, 0.0, 0.8, 2.0, 0.0},
    };

    for (auto& shot : fractalShots) {
        std::cout << "  " << shot.name << "...\n";
        auto frac = std::make_unique<ComplexFractal>();

        // Set formula
        frac->setFormula(shot.formulaIdx);

        // Set parameters via setParam
        frac->setParam("re_z0", 0.0);
        frac->setParam("im_z0", 0.0);

        // Set exponent for formulas that use it
        if (shot.formulaIdx <= 3) { // Multibrot, Burning Ship, Tricorn, Phoenix
            frac->setParam("re_n", shot.reN);
            frac->setParam("im_n", shot.imN);
        }
        if (shot.formulaIdx == 4) { // Nova
            frac->setParam("re_n", shot.reN);
            frac->setParam("im_n", shot.imN);
            frac->setParam("relax_re", 1.0);
            frac->setParam("relax_im", 0.0);
        }

        // Set max iterations higher for deep zooms
        int maxIter = (shot.zoom > 10) ? 1000 : 256;
        frac->setParam("max_iterations", (double)maxIter);

        // Set view
        frac->setCenter(shot.centerX, shot.centerY);
        frac->setZoom(shot.zoom);

        // Dispatch twice: first compiles shader, second renders
        frac->dispatchCompute(W, H);
        frac->dispatchCompute(W, H);

        GLuint tex = frac->getTexture();
        if (tex) saveScreenshot(tex, W, H, shot.filename);
    }

    // ═══ PENDULUM PHASE SPACE ════════════════════════════════
    std::cout << "\n--- Pendulum Phase Space ---\n";

    struct PendulumShot {
        const char* name;
        const char* filename;
        int measure;  // 0=flip, 1=lyapunov, 2=energy, 3=velocity, 4=periodicity
        // Starting parameter variations
        double omega1, omega2;  // initial angular velocities
        double L1, L2;          // arm lengths
    };

    PendulumShot pendulumShots[] = {
        // Flip time with zero initial velocity (classic)
        {"Flip Time (classic)", "screenshots/pendulum_flip_time.png",
         0, 0.0, 0.0, 1.0, 1.0},

        // Lyapunov exponent — shows chaos vs stability
        {"Lyapunov Exponent", "screenshots/pendulum_lyapunov.png",
         1, 0.0, 0.0, 1.0, 1.0},

        // Energy variation — numerical sensitivity
        {"Energy Variation", "screenshots/pendulum_energy.png",
         2, 0.0, 0.0, 1.0, 1.0},

        // Flip time with asymmetric arms
        {"Flip Time (L1=0.5, L2=1.5)", "screenshots/pendulum_asymmetric.png",
         0, 0.0, 0.0, 0.5, 1.5},

        // Periodicity — return-to-start measure
        {"Periodicity", "screenshots/pendulum_periodicity.png",
         4, 0.0, 0.0, 1.0, 1.0},

        // Flip time with initial angular velocity
        {"Flip Time (omega1=2)", "screenshots/pendulum_spinning.png",
         0, 2.0, 0.0, 1.0, 1.0},

        // Lyapunov with heavy lower mass
        {"Lyapunov (m2=5)", "screenshots/pendulum_heavy.png",
         1, 0.0, 0.0, 1.0, 1.0},

        // Final angular velocity
        {"Final Angular Velocity", "screenshots/pendulum_velocity.png",
         3, 0.0, 0.0, 1.0, 1.0},
    };

    for (auto& shot : pendulumShots) {
        std::cout << "  " << shot.name << "...\n";
        auto pend = std::make_unique<PendulumPhaseSpace>();

        // Set parameters
        pend->setParam("omega1", shot.omega1);
        pend->setParam("omega2", shot.omega2);
        pend->setParam("L1", shot.L1);
        pend->setParam("L2", shot.L2);

        // Set stability measure
        pend->setMeasure(shot.measure);

        // Special params
        if (std::string(shot.name).find("m2=5") != std::string::npos) {
            pend->setParam("m2", 5.0);
        }

        // Dispatch: first compiles, second renders
        pend->dispatchCompute(W, H);
        pend->dispatchCompute(W, H);

        GLuint tex = pend->getTexture();
        if (tex) saveScreenshot(tex, W, H, shot.filename);
    }

    std::cout << "\n=== All varied screenshots saved ===\n";

    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}
