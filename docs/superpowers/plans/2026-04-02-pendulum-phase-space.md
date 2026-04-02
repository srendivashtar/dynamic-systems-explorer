# Pendulum Phase Space Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the standalone DoublePendulum with a GPU-accelerated phase space stability map featuring 5 stability measures and an interactive live simulation side panel.

**Architecture:** New `PendulumPhaseSpace` class follows the `ComplexFractal` pattern — GPU compute shader per pixel, axis-selectable variables, ColormapManager integration. Live simulations run on CPU in a side panel with pendulum animation and phase trajectory. Space bar launches sims from cursor position, backspace clears them.

**Tech Stack:** C++20, OpenGL 4.3 compute shaders (GLSL 430), ImGui (docking), ImPlot, GLM, GLFW

---

### Task 1: Add diverging colormaps

**Files:**
- Modify: `src/render/colormap.cpp`

- [ ] **Step 1: Add Blue-White-Red and Green-White-Purple presets**

In `src/render/colormap.cpp`, add these two entries at the end of the constructor, before the closing `}`:

```cpp
    m_maps.push_back({"Blue-White-Red", {
        {0.0f, 0.0f, 0.7f}, {0.3f, 0.5f, 1.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 0.5f, 0.3f}, {0.7f, 0.0f, 0.0f}
    }});

    m_maps.push_back({"Green-White-Purple", {
        {0.0f, 0.5f, 0.2f}, {0.5f, 0.9f, 0.5f}, {1.0f, 1.0f, 1.0f}, {0.8f, 0.5f, 0.9f}, {0.5f, 0.0f, 0.6f}
    }});
```

- [ ] **Step 2: Build and verify**

Run: `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`
Expected: BUILD SUCCEEDED

- [ ] **Step 3: Commit**

```bash
git add src/render/colormap.cpp
git commit -m "feat: add diverging colormap presets for phase space visualization"
```

---

### Task 2: Add key event forwarding to DynamicSystem and App

**Files:**
- Modify: `src/systems/system.h`
- Modify: `src/app.h`
- Modify: `src/app.cpp`
- Modify: `src/main.cpp`

- [ ] **Step 1: Add onKeyPress to DynamicSystem base**

In `src/systems/system.h`, add after the `onDrag` line:

```cpp
    virtual void onKeyPress(int key) {}
```

- [ ] **Step 2: Add handleKeyPress and viewportMousePos to App**

In `src/app.h`, add to the public section after `handleMouseDrag`:

```cpp
    void handleKeyPress(int key);
    double viewportMouseX = 0, viewportMouseY = 0; // normalized [0,1] within viewport
```

In `src/app.cpp`, add the implementation before the export stubs:

```cpp
void App::handleKeyPress(int key) {
    m_systems[m_currentSystem]->onKeyPress(key);
}
```

- [ ] **Step 3: Track mouse position in viewport and forward to viewport coords**

In `src/app.cpp` `drawViewport()`, after `viewportHovered = ImGui::IsWindowHovered();` add:

```cpp
    if (viewportHovered) {
        ImVec2 mousePos = ImGui::GetMousePos();
        ImVec2 winPos = ImGui::GetWindowPos();
        ImVec2 contentMin = ImGui::GetCursorScreenPos();
        viewportMouseX = (mousePos.x - contentMin.x) / std::max(1.0f, size.x);
        viewportMouseY = (mousePos.y - contentMin.y) / std::max(1.0f, size.y);
    }
```

Note: `size` is already computed as `ImGui::GetContentRegionAvail()` right after this block. Move `viewportHovered` and the mouse tracking to after `size` is computed. The full sequence in `drawViewport` should be:

```cpp
    auto size = ImGui::GetContentRegionAvail();
    viewportWidth = std::max(1, static_cast<int>(size.x));
    viewportHeight = std::max(1, static_cast<int>(size.y));
    viewportHovered = ImGui::IsWindowHovered();
    if (viewportHovered) {
        ImVec2 mousePos = ImGui::GetMousePos();
        ImVec2 contentMin = ImGui::GetCursorScreenPos();
        viewportMouseX = (mousePos.x - contentMin.x) / std::max(1.0f, size.x);
        viewportMouseY = (mousePos.y - contentMin.y) / std::max(1.0f, size.y);
    }
```

- [ ] **Step 4: Forward key events from GLFW callback in main.cpp**

In `src/main.cpp`, replace:

```cpp
    glfwSetKeyCallback(win, ImGui_ImplGlfw_KeyCallback);
```

With:

```cpp
    glfwSetKeyCallback(win, [](GLFWwindow* w, int key, int scancode, int action, int mods) {
        ImGui_ImplGlfw_KeyCallback(w, key, scancode, action, mods);
        if (action == GLFW_PRESS && g_app && g_app->viewportHovered) {
            g_app->handleKeyPress(key);
        }
    });
```

- [ ] **Step 5: Build and verify**

Run: `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`
Expected: BUILD SUCCEEDED

- [ ] **Step 6: Commit**

```bash
git add src/systems/system.h src/app.h src/app.cpp src/main.cpp
git commit -m "feat: add key event forwarding and viewport mouse tracking"
```

---

### Task 3: Create PendulumPhaseSpace header

**Files:**
- Create: `src/systems/pendulum_phase_space.h`

- [ ] **Step 1: Write the header**

Create `src/systems/pendulum_phase_space.h`:

```cpp
#pragma once
#include "system.h"
#include "../render/colormap.h"
#include <glad/gl.h>
#include <imgui.h>
#include <glm/glm.hpp>
#include <vector>
#include <string>
#include <array>

struct PhaseVarState {
    std::string id;
    std::string label;
    double value, min, max;
};

struct LiveSim {
    double theta1, theta2, omega1, omega2;
    double L1, L2, m1, m2, g;
    std::vector<glm::dvec2> tipTrace;
    std::vector<glm::dvec2> phaseTrace;
    ImU32 color;
};

class PendulumPhaseSpace : public DynamicSystem {
public:
    PendulumPhaseSpace();
    ~PendulumPhaseSpace();

    const char* name() const override { return "Pendulum Phase Space"; }
    std::vector<ParamDescriptor>& params() override { return m_sliderParams; }
    void setParam(const std::string& name, double value) override;
    void step(double) override {}
    void reset() override;

    bool usesGpu() const override { return true; }
    unsigned int getTexture() const override { return m_texture; }
    void dispatchCompute(int w, int h) override;

    void onScroll(double xoff, double yoff, bool ctrl, bool shift, bool alt) override;
    void onDrag(double dx, double dy) override;
    void onKeyPress(int key) override;

    int axisX() const { return m_axisX; }
    int axisY() const { return m_axisY; }
    void setAxisX(int idx);
    void setAxisY(int idx);

    const std::vector<PhaseVarState>& allVars() const { return m_allVars; }
    const std::string& lastError() const { return m_lastError; }
    int measure() const { return m_measure; }
    const std::vector<LiveSim>& liveSims() const { return m_liveSims; }

    void drawCustomUI();
    void drawSimPanel();

    // Called by App to pass cursor position for sim launching
    void setCursorPos(double normX, double normY);

    // Advance all live simulations by one frame
    void stepLiveSims(int stepsPerFrame, double dt);

private:
    std::vector<PhaseVarState> m_allVars;
    std::vector<ParamDescriptor> m_sliderParams;

    int m_axisX = 0, m_axisY = 1; // theta1, theta2
    double m_centerX = 0.0, m_centerY = 0.0;
    double m_zoom = 1.0;
    int m_maxSteps = 1000;
    int m_measure = 0;
    float m_dt = 0.01f;
    bool m_dirty = true;
    bool m_shaderDirty = true;
    std::string m_lastError;

    GLuint m_computeProgram = 0;
    GLuint m_texture = 0;
    int m_texW = 0, m_texH = 0;

    ColormapManager m_colormap;
    bool m_colormapReady = false;
    float m_colorScale = 1.0f;
    float m_colorOffset = 0.0f;

    // Live simulations
    std::vector<LiveSim> m_liveSims;
    double m_cursorNormX = 0.5, m_cursorNormY = 0.5;

    static constexpr int MAX_LIVE_SIMS = 8;
    static constexpr std::array<ImU32, 8> SIM_COLORS = {
        IM_COL32(255, 100, 100, 255), IM_COL32(100, 255, 100, 255),
        IM_COL32(100, 100, 255, 255), IM_COL32(255, 255, 100, 255),
        IM_COL32(255, 100, 255, 255), IM_COL32(100, 255, 255, 255),
        IM_COL32(255, 180, 100, 255), IM_COL32(180, 100, 255, 255),
    };

    void rebuildVars();
    void rebuildSliders();
    void recompileShader();
    void ensureTexture(int w, int h);
    std::string buildShaderSource();
    std::vector<std::string> varUniformNames() const;

    // Map normalized viewport coords to axis values
    double cursorToAxisX(double normX) const;
    double cursorToAxisY(double normY) const;

    // RK4 step for live sim (CPU)
    static void rk4Step(LiveSim& sim, double dt);
    static glm::dvec2 tipPosition(const LiveSim& sim);
};
```

- [ ] **Step 2: Verify header compiles (no .cpp yet, just syntax check)**

This is verified in the next task when we build.

---

### Task 4: Create PendulumPhaseSpace core implementation (variables, params, GPU plumbing)

**Files:**
- Create: `src/systems/pendulum_phase_space.cpp`
- Modify: `CMakeLists.txt`

- [ ] **Step 1: Write the core implementation**

Create `src/systems/pendulum_phase_space.cpp`:

```cpp
#include "pendulum_phase_space.h"
#include <imgui.h>
#include <implot.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <cmath>

static const char* MEASURE_NAMES[] = {
    "Flip Time", "Lyapunov Exponent", "Energy Variation",
    "Final Angular Velocity", "Periodicity"
};
static constexpr int NUM_MEASURES = 5;

// ── Variables ──────────────────────────────────────────────────

static std::vector<PhaseVarState> makeVars() {
    const double PI = 3.14159265358979323846;
    return {
        {"theta1", "\xCE\xB8\xE2\x82\x81", 2.0,    -PI, PI},
        {"theta2", "\xCE\xB8\xE2\x82\x82", 2.5,    -PI, PI},
        {"omega1", "\xCF\x89\xE2\x82\x81", 0.0,    -10.0, 10.0},
        {"omega2", "\xCF\x89\xE2\x82\x82", 0.0,    -10.0, 10.0},
        {"L1",     "L\xE2\x82\x81",         1.0,    0.1, 3.0},
        {"L2",     "L\xE2\x82\x82",         1.0,    0.1, 3.0},
        {"m1",     "m\xE2\x82\x81",         1.0,    0.1, 10.0},
        {"m2",     "m\xE2\x82\x82",         1.0,    0.1, 10.0},
        {"gravity", "g",                     9.81,   0.1, 20.0},
    };
}

// ── Constructor / Destructor ───────────────────────────────────

PendulumPhaseSpace::PendulumPhaseSpace() {
    rebuildVars();
    m_centerX = 0.0;
    m_centerY = 0.0;
    rebuildSliders();
}

PendulumPhaseSpace::~PendulumPhaseSpace() {
    if (m_texture) glDeleteTextures(1, &m_texture);
    if (m_computeProgram) glDeleteProgram(m_computeProgram);
}

void PendulumPhaseSpace::rebuildVars() {
    m_allVars = makeVars();
}

void PendulumPhaseSpace::rebuildSliders() {
    m_sliderParams.clear();
    for (int i = 0; i < (int)m_allVars.size(); i++) {
        if (i == m_axisX || i == m_axisY) continue;
        auto& v = m_allVars[i];
        m_sliderParams.push_back({v.id, v.min, v.max, v.value, v.value});
    }
    m_sliderParams.push_back({"max_steps", 100, 10000, (double)m_maxSteps, (double)m_maxSteps});
}

std::vector<std::string> PendulumPhaseSpace::varUniformNames() const {
    std::vector<std::string> names;
    for (auto& v : m_allVars) names.push_back(v.id);
    return names;
}

// ── Axis config ────────────────────────────────────────────────

void PendulumPhaseSpace::setAxisX(int idx) {
    if (idx == m_axisY || idx < 0 || idx >= (int)m_allVars.size()) return;
    m_axisX = idx;
    m_centerX = m_allVars[idx].value;
    rebuildSliders();
    m_shaderDirty = true;
    m_dirty = true;
}

void PendulumPhaseSpace::setAxisY(int idx) {
    if (idx == m_axisX || idx < 0 || idx >= (int)m_allVars.size()) return;
    m_axisY = idx;
    m_centerY = m_allVars[idx].value;
    rebuildSliders();
    m_shaderDirty = true;
    m_dirty = true;
}

// ── Parameters ─────────────────────────────────────────────────

void PendulumPhaseSpace::setParam(const std::string& name, double value) {
    for (auto& p : m_sliderParams) {
        if (p.name == name) { p.value = value; break; }
    }
    if (name == "max_steps") {
        m_maxSteps = (int)value;
        m_dirty = true;
        return;
    }
    for (auto& v : m_allVars) {
        if (v.id == name) { v.value = value; m_dirty = true; return; }
    }
}

void PendulumPhaseSpace::reset() {
    m_allVars = makeVars();
    m_axisX = 0; m_axisY = 1;
    m_centerX = 0.0; m_centerY = 0.0;
    m_zoom = 1.0;
    m_maxSteps = 1000;
    m_measure = 0;
    m_liveSims.clear();
    rebuildSliders();
    m_shaderDirty = true;
    m_dirty = true;
}

// ── GPU texture ────────────────────────────────────────────────

void PendulumPhaseSpace::ensureTexture(int w, int h) {
    if (m_texW == w && m_texH == h && m_texture) return;
    if (m_texture) glDeleteTextures(1, &m_texture);
    glGenTextures(1, &m_texture);
    glBindTexture(GL_TEXTURE_2D, m_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    m_texW = w; m_texH = h;
    m_dirty = true;
}

// ── Interaction ────────────────────────────────────────────────

void PendulumPhaseSpace::onScroll(double, double yoff, bool ctrl, bool shift, bool alt) {
    if (!ctrl && !shift && !alt) {
        m_zoom *= (yoff > 0) ? 1.1 : 0.9;
        m_dirty = true;
        return;
    }

    std::vector<int> fractalParams;
    for (int i = 0; i < (int)m_sliderParams.size(); i++) {
        if (m_sliderParams[i].name != "max_steps")
            fractalParams.push_back(i);
    }
    if (fractalParams.empty()) return;

    int idx = (ctrl ? 1 : 0) + (shift ? 2 : 0) + (alt ? 4 : 0) - 1;
    if (idx < 0 || idx >= (int)fractalParams.size()) return;

    auto& p = m_sliderParams[fractalParams[idx]];
    double range = p.max - p.min;
    double step = range * 0.02 * (yoff > 0 ? 1.0 : -1.0);
    p.value = std::max(p.min, std::min(p.max, p.value + step));
    setParam(p.name, p.value);
}

void PendulumPhaseSpace::onDrag(double dx, double dy) {
    double rangeX = m_allVars[m_axisX].max - m_allVars[m_axisX].min;
    double rangeY = m_allVars[m_axisY].max - m_allVars[m_axisY].min;
    double scale = 1.0 / m_zoom;
    m_centerX -= dx * rangeX * scale / m_texW;
    m_centerY += dy * rangeY * scale / m_texH;
    m_dirty = true;
}

void PendulumPhaseSpace::setCursorPos(double normX, double normY) {
    m_cursorNormX = normX;
    m_cursorNormY = normY;
}

double PendulumPhaseSpace::cursorToAxisX(double normX) const {
    double rangeX = m_allVars[m_axisX].max - m_allVars[m_axisX].min;
    double scale = rangeX / m_zoom;
    return m_centerX + (normX - 0.5) * scale;
}

double PendulumPhaseSpace::cursorToAxisY(double normY) const {
    double rangeY = m_allVars[m_axisY].max - m_allVars[m_axisY].min;
    double scale = rangeY / m_zoom;
    // Y is flipped (ImGui top=0, our axes bottom=0)
    return m_centerY - (normY - 0.5) * scale;
}

// ── Key handling ───────────────────────────────────────────────

void PendulumPhaseSpace::onKeyPress(int key) {
    if (key == GLFW_KEY_SPACE) {
        // Launch a new live sim at cursor position
        if ((int)m_liveSims.size() >= MAX_LIVE_SIMS) {
            m_liveSims.erase(m_liveSims.begin());
        }
        LiveSim sim;
        // Start from current variable values
        sim.theta1 = m_allVars[0].value;
        sim.theta2 = m_allVars[1].value;
        sim.omega1 = m_allVars[2].value;
        sim.omega2 = m_allVars[3].value;
        sim.L1 = m_allVars[4].value;
        sim.L2 = m_allVars[5].value;
        sim.m1 = m_allVars[6].value;
        sim.m2 = m_allVars[7].value;
        sim.g  = m_allVars[8].value;
        // Override axis variables with cursor position
        double axisValX = cursorToAxisX(m_cursorNormX);
        double axisValY = cursorToAxisY(m_cursorNormY);
        double* vars[] = {&sim.theta1, &sim.theta2, &sim.omega1, &sim.omega2,
                          &sim.L1, &sim.L2, &sim.m1, &sim.m2, &sim.g};
        *vars[m_axisX] = axisValX;
        *vars[m_axisY] = axisValY;
        sim.color = SIM_COLORS[m_liveSims.size() % MAX_LIVE_SIMS];
        m_liveSims.push_back(sim);
    } else if (key == GLFW_KEY_BACKSPACE) {
        m_liveSims.clear();
    }
}

// ── Live simulation (CPU RK4) ──────────────────────────────────

void PendulumPhaseSpace::rk4Step(LiveSim& s, double dt) {
    auto deriv = [&](double t1, double t2, double w1, double w2) {
        double dth = t1 - t2;
        double M = s.m1 + s.m2;
        double cosd = cos(dth), sind = sin(dth);
        double den1 = M * s.L1 - s.m2 * s.L1 * cosd * cosd;
        double den2 = (s.L2 / s.L1) * den1;
        double a1 = (s.m2*s.L1*w1*w1*sind*cosd + s.m2*s.g*sin(t2)*cosd
                    + s.m2*s.L2*w2*w2*sind - M*s.g*sin(t1)) / den1;
        double a2 = (-s.m2*s.L2*w2*w2*sind*cosd
                    + M*(s.g*sin(t1)*cosd - s.L1*w1*w1*sind - s.g*sin(t2))) / den2;
        return glm::dvec4{w1, w2, a1, a2};
    };
    auto st = glm::dvec4{s.theta1, s.theta2, s.omega1, s.omega2};
    auto k1 = deriv(st.x, st.y, st.z, st.w);
    auto h = st + 0.5*dt*k1;
    auto k2 = deriv(h.x, h.y, h.z, h.w);
    h = st + 0.5*dt*k2;
    auto k3 = deriv(h.x, h.y, h.z, h.w);
    h = st + dt*k3;
    auto k4 = deriv(h.x, h.y, h.z, h.w);
    auto ds = (k1 + 2.0*k2 + 2.0*k3 + k4) / 6.0;
    s.theta1 += dt*ds.x; s.theta2 += dt*ds.y;
    s.omega1 += dt*ds.z; s.omega2 += dt*ds.w;
}

glm::dvec2 PendulumPhaseSpace::tipPosition(const LiveSim& s) {
    return {s.L1*sin(s.theta1) + s.L2*sin(s.theta2),
           -s.L1*cos(s.theta1) - s.L2*cos(s.theta2)};
}

void PendulumPhaseSpace::stepLiveSims(int stepsPerFrame, double dt) {
    for (auto& sim : m_liveSims) {
        for (int i = 0; i < stepsPerFrame; i++) {
            rk4Step(sim, dt);
        }
        sim.tipTrace.push_back(tipPosition(sim));
        if (sim.tipTrace.size() > 5000) sim.tipTrace.erase(sim.tipTrace.begin());
        sim.phaseTrace.push_back({sim.theta1, sim.theta2});
        if (sim.phaseTrace.size() > 5000) sim.phaseTrace.erase(sim.phaseTrace.begin());
    }
}
```

- [ ] **Step 2: Add source file to CMakeLists.txt**

In `CMakeLists.txt`, in the `add_executable` block, add after `src/systems/complex_fractal.cpp`:

```
    src/systems/pendulum_phase_space.cpp
```

Also add it to the test executable in `tests/CMakeLists.txt` after `${CMAKE_SOURCE_DIR}/src/systems/complex_fractal.cpp`:

```
    ${CMAKE_SOURCE_DIR}/src/systems/pendulum_phase_space.cpp
```

- [ ] **Step 3: Build and verify**

Run: `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`
Expected: BUILD SUCCEEDED (linker error for missing `buildShaderSource` and shader methods is OK — we add those next)

If there's a linker error about `buildShaderSource`, `recompileShader`, or `dispatchCompute`, that's expected and resolved in Task 5.

- [ ] **Step 4: Commit**

```bash
git add src/systems/pendulum_phase_space.h src/systems/pendulum_phase_space.cpp CMakeLists.txt tests/CMakeLists.txt
git commit -m "feat: add PendulumPhaseSpace core (variables, params, CPU sim, interaction)"
```

---

### Task 5: Implement GPU compute shader generation and dispatch

**Files:**
- Modify: `src/systems/pendulum_phase_space.cpp` (append shader methods)

- [ ] **Step 1: Add the shader source builder**

Append to `src/systems/pendulum_phase_space.cpp`:

```cpp
// ── Shader generation ──────────────────────────────────────────

std::string PendulumPhaseSpace::buildShaderSource() {
    std::ostringstream s;

    s << "#version 430\n\n";
    s << "layout(local_size_x = 16, local_size_y = 16) in;\n";
    s << "layout(rgba32f, binding = 0) uniform image2D outTex;\n\n";

    // Variable uniforms
    auto names = varUniformNames();
    for (auto& v : names) {
        s << "uniform float " << v << ";\n";
    }
    s << "\n";
    s << "uniform int u_axis_x;\n";
    s << "uniform int u_axis_y;\n";
    s << "uniform vec2 u_center;\n";
    s << "uniform vec2 u_range;\n";  // axis range
    s << "uniform float u_zoom;\n";
    s << "uniform int u_max_steps;\n";
    s << "uniform int u_measure;\n";
    s << "uniform float u_dt;\n";
    s << "uniform ivec2 u_resolution;\n";
    s << "layout(binding = 1) uniform sampler1D u_colormap;\n\n";

    // RK4 double pendulum integrator
    s << R"(
struct State { float t1, t2, w1, w2; };

vec4 derivs(State s, float L1, float L2, float m1, float m2, float g) {
    float dth = s.t1 - s.t2;
    float M = m1 + m2;
    float cosd = cos(dth), sind = sin(dth);
    float den1 = M * L1 - m2 * L1 * cosd * cosd;
    float den2 = (L2 / L1) * den1;
    float a1 = (m2*L1*s.w1*s.w1*sind*cosd + m2*g*sin(s.t2)*cosd
               + m2*L2*s.w2*s.w2*sind - M*g*sin(s.t1)) / den1;
    float a2 = (-m2*L2*s.w2*s.w2*sind*cosd
               + M*(g*sin(s.t1)*cosd - L1*s.w1*s.w1*sind - g*sin(s.t2))) / den2;
    return vec4(s.w1, s.w2, a1, a2);
}

State rk4(State s, float L1, float L2, float m1, float m2, float g, float dt) {
    vec4 k1 = derivs(s, L1, L2, m1, m2, g);
    State h;
    h.t1 = s.t1 + 0.5*dt*k1.x; h.t2 = s.t2 + 0.5*dt*k1.y;
    h.w1 = s.w1 + 0.5*dt*k1.z; h.w2 = s.w2 + 0.5*dt*k1.w;
    vec4 k2 = derivs(h, L1, L2, m1, m2, g);
    h.t1 = s.t1 + 0.5*dt*k2.x; h.t2 = s.t2 + 0.5*dt*k2.y;
    h.w1 = s.w1 + 0.5*dt*k2.z; h.w2 = s.w2 + 0.5*dt*k2.w;
    vec4 k3 = derivs(h, L1, L2, m1, m2, g);
    h.t1 = s.t1 + dt*k3.x; h.t2 = s.t2 + dt*k3.y;
    h.w1 = s.w1 + dt*k3.z; h.w2 = s.w2 + dt*k3.w;
    vec4 k4 = derivs(h, L1, L2, m1, m2, g);
    vec4 ds = (k1 + 2.0*k2 + 2.0*k3 + k4) / 6.0;
    State r;
    r.t1 = s.t1 + dt*ds.x; r.t2 = s.t2 + dt*ds.y;
    r.w1 = s.w1 + dt*ds.z; r.w2 = s.w2 + dt*ds.w;
    return r;
}

float energy(State s, float L1, float L2, float m1, float m2, float g) {
    float T = 0.5*m1*L1*L1*s.w1*s.w1
            + 0.5*m2*(L1*L1*s.w1*s.w1 + L2*L2*s.w2*s.w2
                      + 2.0*L1*L2*s.w1*s.w2*cos(s.t1 - s.t2));
    float V = -(m1+m2)*g*L1*cos(s.t1) - m2*g*L2*cos(s.t2);
    return T + V;
}

const float PI = 3.14159265;

void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_resolution.x || px.y >= u_resolution.y) return;

    // Map pixel to axis values
    float ax = u_center.x + (float(px.x)/float(u_resolution.x) - 0.5) * u_range.x / u_zoom;
    float ay = u_center.y + (float(px.y)/float(u_resolution.y) - 0.5) * u_range.y / u_zoom;

    // Build variable array
    float vars[9] = float[9](theta1, theta2, omega1, omega2, L1, L2, m1, m2, gravity);
    vars[u_axis_x] = ax;
    vars[u_axis_y] = ay;

    State s;
    s.t1 = vars[0]; s.t2 = vars[1]; s.w1 = vars[2]; s.w2 = vars[3];
    float pL1 = vars[4], pL2 = vars[5], pm1 = vars[6], pm2 = vars[7], pg = vars[8];

    float result = 0.0;

    if (u_measure == 0) {
        // Flip time
        for (int i = 0; i < u_max_steps; i++) {
            s = rk4(s, pL1, pL2, pm1, pm2, pg, u_dt);
            if (abs(s.t1) > PI || abs(s.t2) > PI) {
                result = float(i) / float(u_max_steps);
                break;
            }
            if (i == u_max_steps - 1) result = 1.0;
        }
    } else if (u_measure == 1) {
        // Lyapunov exponent
        float eps = 1e-5;
        State s2 = s;
        s2.t1 += eps;
        float lyap = 0.0;
        int count = 0;
        for (int i = 0; i < u_max_steps; i++) {
            s  = rk4(s,  pL1, pL2, pm1, pm2, pg, u_dt);
            s2 = rk4(s2, pL1, pL2, pm1, pm2, pg, u_dt);
            if ((i + 1) % 10 == 0) {
                float d = sqrt((s2.t1-s.t1)*(s2.t1-s.t1) + (s2.t2-s.t2)*(s2.t2-s.t2)
                              +(s2.w1-s.w1)*(s2.w1-s.w1) + (s2.w2-s.w2)*(s2.w2-s.w2));
                if (d > 0.0) {
                    lyap += log(d / eps);
                    count++;
                    float scale = eps / d;
                    s2.t1 = s.t1 + (s2.t1 - s.t1) * scale;
                    s2.t2 = s.t2 + (s2.t2 - s.t2) * scale;
                    s2.w1 = s.w1 + (s2.w1 - s.w1) * scale;
                    s2.w2 = s.w2 + (s2.w2 - s.w2) * scale;
                }
            }
        }
        float exponent = count > 0 ? lyap / (float(count) * 10.0 * u_dt) : 0.0;
        // Map: -5..+5 -> 0..1
        result = clamp(exponent / 10.0 + 0.5, 0.0, 1.0);
    } else if (u_measure == 2) {
        // Energy variation
        float E0 = energy(s, pL1, pL2, pm1, pm2, pg);
        float maxVar = 0.0;
        for (int i = 0; i < u_max_steps; i++) {
            s = rk4(s, pL1, pL2, pm1, pm2, pg, u_dt);
            float E = energy(s, pL1, pL2, pm1, pm2, pg);
            float v = abs(E - E0) / max(abs(E0), 1e-10);
            maxVar = max(maxVar, v);
        }
        // Map log10 variation: -10..2 -> 0..1
        float logVar = log(max(maxVar, 1e-10)) / log(10.0);
        result = clamp((logVar + 10.0) / 12.0, 0.0, 1.0);
    } else if (u_measure == 3) {
        // Final angular velocity
        for (int i = 0; i < u_max_steps; i++) {
            s = rk4(s, pL1, pL2, pm1, pm2, pg, u_dt);
        }
        result = clamp((abs(s.w1) + abs(s.w2)) / 20.0, 0.0, 1.0);
    } else if (u_measure == 4) {
        // Periodicity
        float initT1 = s.t1, initT2 = s.t2, initW1 = s.w1, initW2 = s.w2;
        float minDist = 1e10;
        int skip = u_max_steps / 10;
        for (int i = 0; i < u_max_steps; i++) {
            s = rk4(s, pL1, pL2, pm1, pm2, pg, u_dt);
            if (i > skip) {
                float dt1 = s.t1 - initT1, dt2 = s.t2 - initT2;
                float dw1 = s.w1 - initW1, dw2 = s.w2 - initW2;
                float d = sqrt(dt1*dt1 + dt2*dt2 + dw1*dw1 + dw2*dw2);
                minDist = min(minDist, d);
            }
        }
        result = exp(-minDist * 5.0);
    }

    vec4 color = texture(u_colormap, result);
    imageStore(outTex, px, color);
}
)";

    return s.str();
}
```

- [ ] **Step 2: Add recompileShader and dispatchCompute**

Append to `src/systems/pendulum_phase_space.cpp`:

```cpp
// ── Shader compile & dispatch ──────────────────────────────────

void PendulumPhaseSpace::recompileShader() {
    if (!m_shaderDirty) return;
    m_shaderDirty = false;

    if (m_computeProgram) { glDeleteProgram(m_computeProgram); m_computeProgram = 0; }

    std::string src = buildShaderSource();
    const char* c = src.c_str();

    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader, 1, &c, nullptr);
    glCompileShader(shader);

    int ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetShaderInfoLog(shader, sizeof(buf), nullptr, buf);
        m_lastError = std::string("Shader compile: ") + buf;
        std::cerr << "[PendulumPhaseSpace] GLSL error:\n" << buf << "\n";
        std::cerr << "--- Source ---\n" << src << "\n";
        glDeleteShader(shader);
        return;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, shader);
    glLinkProgram(prog);
    glDeleteShader(shader);

    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetProgramInfoLog(prog, sizeof(buf), nullptr, buf);
        m_lastError = std::string("Shader link: ") + buf;
        std::cerr << "[PendulumPhaseSpace] Link error:\n" << buf << "\n";
        glDeleteProgram(prog);
        return;
    }

    m_computeProgram = prog;
    m_lastError.clear();
    m_dirty = true;
}

void PendulumPhaseSpace::dispatchCompute(int w, int h) {
    if (!m_colormapReady) {
        m_colormap.init();
        m_colormapReady = true;
    }

    recompileShader();
    ensureTexture(w, h);
    if (!m_dirty || !m_computeProgram) return;

    glUseProgram(m_computeProgram);
    glBindImageTexture(0, m_texture, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_1D, m_colormap.texture());
    glUniform1i(glGetUniformLocation(m_computeProgram, "u_colormap"), 1);

    // Set variable uniforms
    auto names = varUniformNames();
    for (int i = 0; i < (int)names.size(); i++) {
        GLint loc = glGetUniformLocation(m_computeProgram, names[i].c_str());
        if (loc >= 0) glUniform1f(loc, (float)m_allVars[i].value);
    }

    // Axis range
    float rangeX = (float)(m_allVars[m_axisX].max - m_allVars[m_axisX].min);
    float rangeY = (float)(m_allVars[m_axisY].max - m_allVars[m_axisY].min);

    glUniform1i(glGetUniformLocation(m_computeProgram, "u_axis_x"), m_axisX);
    glUniform1i(glGetUniformLocation(m_computeProgram, "u_axis_y"), m_axisY);
    glUniform2f(glGetUniformLocation(m_computeProgram, "u_center"), (float)m_centerX, (float)m_centerY);
    glUniform2f(glGetUniformLocation(m_computeProgram, "u_range"), rangeX, rangeY);
    glUniform1f(glGetUniformLocation(m_computeProgram, "u_zoom"), (float)m_zoom);
    glUniform1i(glGetUniformLocation(m_computeProgram, "u_max_steps"), m_maxSteps);
    glUniform1i(glGetUniformLocation(m_computeProgram, "u_measure"), m_measure);
    glUniform1f(glGetUniformLocation(m_computeProgram, "u_dt"), m_dt);
    glUniform2i(glGetUniformLocation(m_computeProgram, "u_resolution"), w, h);

    glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    glActiveTexture(GL_TEXTURE0);
    m_dirty = false;
}
```

- [ ] **Step 3: Build and verify**

Run: `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`
Expected: BUILD SUCCEEDED (may have linker warnings about drawCustomUI/drawSimPanel — resolved in next task)

- [ ] **Step 4: Commit**

```bash
git add src/systems/pendulum_phase_space.cpp
git commit -m "feat: add GPU compute shader and dispatch for phase space stability map"
```

---

### Task 6: Implement custom UI and simulation panel

**Files:**
- Modify: `src/systems/pendulum_phase_space.cpp` (append UI methods)

- [ ] **Step 1: Add drawCustomUI**

Append to `src/systems/pendulum_phase_space.cpp`:

```cpp
// ── Custom UI ──────────────────────────────────────────────────

void PendulumPhaseSpace::drawCustomUI() {
    // Measure selector
    if (ImGui::BeginCombo("Measure", MEASURE_NAMES[m_measure])) {
        for (int i = 0; i < NUM_MEASURES; i++) {
            if (ImGui::Selectable(MEASURE_NAMES[i], i == m_measure)) {
                m_measure = i;
                m_dirty = true;
            }
        }
        ImGui::EndCombo();
    }

    // Axis selectors
    ImGui::Separator();
    ImGui::Text("Axis Mapping");

    if (ImGui::BeginCombo("X Axis", m_allVars[m_axisX].label.c_str())) {
        for (int i = 0; i < (int)m_allVars.size(); i++) {
            if (i == m_axisY) continue;
            if (ImGui::Selectable(m_allVars[i].label.c_str(), i == m_axisX)) {
                setAxisX(i);
            }
        }
        ImGui::EndCombo();
    }

    if (ImGui::BeginCombo("Y Axis", m_allVars[m_axisY].label.c_str())) {
        for (int i = 0; i < (int)m_allVars.size(); i++) {
            if (i == m_axisX) continue;
            if (ImGui::Selectable(m_allVars[i].label.c_str(), i == m_axisY)) {
                setAxisY(i);
            }
        }
        ImGui::EndCombo();
    }

    // Colormap selector
    ImGui::Separator();
    if (ImGui::BeginCombo("Colormap", m_colormap.name(m_colormap.selected()))) {
        for (int i = 0; i < m_colormap.count(); i++) {
            if (ImGui::Selectable(m_colormap.name(i), i == m_colormap.selected())) {
                m_colormap.select(i);
                m_dirty = true;
            }
        }
        ImGui::EndCombo();
    }

    // Integration params
    ImGui::Separator();
    float dt = m_dt;
    if (ImGui::SliderFloat("dt", &dt, 0.001f, 0.1f, "%.4f")) {
        m_dt = dt;
        m_dirty = true;
    }

    ImGui::Separator();
    ImGui::Text("Viewport: (%.4f, %.4f) zoom=%.2f", m_centerX, m_centerY, m_zoom);
    ImGui::Text("Sims: %d/%d  [Space=add, Backspace=clear]", (int)m_liveSims.size(), MAX_LIVE_SIMS);

    if (!m_lastError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
        ImGui::TextWrapped("Error: %s", m_lastError.c_str());
        ImGui::PopStyleColor();
    }
}
```

- [ ] **Step 2: Add drawSimPanel**

Append to `src/systems/pendulum_phase_space.cpp`:

```cpp
void PendulumPhaseSpace::drawSimPanel() {
    if (m_liveSims.empty()) {
        ImGui::TextDisabled("Hover viewport and press Space to launch a simulation");
        return;
    }

    float panelH = ImGui::GetContentRegionAvail().y;
    float halfH = panelH * 0.5f;

    // ── Top half: Physical pendulum animation ──────────────────
    {
        ImVec2 canvasSize(ImGui::GetContentRegionAvail().x, halfH);
        ImVec2 canvasPos = ImGui::GetCursorScreenPos();
        ImDrawList* draw = ImGui::GetWindowDrawList();

        // Background
        draw->AddRectFilled(canvasPos,
            ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y),
            IM_COL32(20, 20, 25, 255));

        float cx = canvasPos.x + canvasSize.x * 0.5f;
        float cy = canvasPos.y + canvasSize.y * 0.35f;
        // Scale: fit ~4 units of pendulum length into canvas
        float maxLen = 0;
        for (auto& sim : m_liveSims) maxLen = std::max(maxLen, (float)(sim.L1 + sim.L2));
        float scale = std::min(canvasSize.x, canvasSize.y) * 0.4f / std::max(maxLen, 0.1f);

        for (auto& sim : m_liveSims) {
            // Draw tip trace
            if (sim.tipTrace.size() > 1) {
                for (size_t i = 1; i < sim.tipTrace.size(); i++) {
                    float x0 = cx + (float)sim.tipTrace[i-1].x * scale;
                    float y0 = cy - (float)sim.tipTrace[i-1].y * scale;
                    float x1 = cx + (float)sim.tipTrace[i].x * scale;
                    float y1 = cy - (float)sim.tipTrace[i].y * scale;
                    float alpha = (float)i / (float)sim.tipTrace.size();
                    ImU32 col = (sim.color & 0x00FFFFFF) | ((ImU32)(alpha * 180) << 24);
                    draw->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), col, 1.0f);
                }
            }

            // Draw pendulum
            float j1x = cx + (float)(sim.L1 * sin(sim.theta1)) * scale;
            float j1y = cy + (float)(sim.L1 * cos(sim.theta1)) * scale;
            float j2x = j1x + (float)(sim.L2 * sin(sim.theta2)) * scale;
            float j2y = j1y + (float)(sim.L2 * cos(sim.theta2)) * scale;

            draw->AddLine(ImVec2(cx, cy), ImVec2(j1x, j1y), sim.color, 2.0f);
            draw->AddLine(ImVec2(j1x, j1y), ImVec2(j2x, j2y), sim.color, 2.0f);
            draw->AddCircleFilled(ImVec2(cx, cy), 3, IM_COL32(200, 200, 200, 255));
            draw->AddCircleFilled(ImVec2(j1x, j1y), 4, sim.color);
            draw->AddCircleFilled(ImVec2(j2x, j2y), 5, sim.color);
        }

        ImGui::Dummy(canvasSize);
    }

    ImGui::Separator();

    // ── Bottom half: Phase trajectory ──────────────────────────
    {
        ImVec2 plotSize(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
        if (ImPlot::BeginPlot("##phase_traj", plotSize, ImPlotFlags_Equal)) {
            ImPlot::SetupAxes(m_allVars[0].label.c_str(), m_allVars[1].label.c_str());

            static std::vector<double> xs, ys;
            for (int si = 0; si < (int)m_liveSims.size(); si++) {
                auto& sim = m_liveSims[si];
                if (sim.phaseTrace.empty()) continue;
                xs.resize(sim.phaseTrace.size());
                ys.resize(sim.phaseTrace.size());
                for (size_t i = 0; i < sim.phaseTrace.size(); i++) {
                    xs[i] = sim.phaseTrace[i].x;
                    ys[i] = sim.phaseTrace[i].y;
                }
                ImVec4 col = ImGui::ColorConvertU32ToFloat4(sim.color);
                ImPlot::PushStyleColor(ImPlotCol_Line, col);
                char label[32];
                snprintf(label, sizeof(label), "Sim %d", si + 1);
                ImPlot::PlotLine(label, xs.data(), ys.data(), (int)sim.phaseTrace.size());
                ImPlot::PopStyleColor();
            }

            ImPlot::EndPlot();
        }
    }
}
```

- [ ] **Step 3: Build and verify**

Run: `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`
Expected: BUILD SUCCEEDED

- [ ] **Step 4: Commit**

```bash
git add src/systems/pendulum_phase_space.cpp
git commit -m "feat: add custom UI and live simulation panel for phase space"
```

---

### Task 7: Wire PendulumPhaseSpace into App

**Files:**
- Modify: `src/app.h`
- Modify: `src/app.cpp`

- [ ] **Step 1: Add Simulation panel and sim panel visibility flag**

In `src/app.h`, add to the private section after `bool m_firstFrame = true;`:

```cpp
    bool m_showSimPanel = true;
```

Add a new private method:

```cpp
    void drawSimulationPanel();
```

- [ ] **Step 2: Update app.cpp includes and init**

In `src/app.cpp`, add include after the existing system includes:

```cpp
#include "systems/pendulum_phase_space.h"
```

Replace the `App::init()` body:

```cpp
void App::init() {
    m_systems.push_back(std::make_unique<LorenzSystem>());
    m_systems.push_back(std::make_unique<PendulumPhaseSpace>());
    m_systems.push_back(std::make_unique<ComplexFractal>());
    m_currentSystem = 2; // start on fractal
}
```

- [ ] **Step 3: Update App::update to step live sims and pass cursor pos**

Replace `App::update()`:

```cpp
void App::update() {
    PROF_SCOPE("App::update");
    auto& sys = m_systems[m_currentSystem];
    if (m_sim.running && !sys->usesGpu()) {
        PROF_SCOPE_COLOR("ODE Integration", 0x44AA44);
        double dt = m_sim.dt * m_sim.speed;
        for (int i = 0; i < m_sim.stepsPerFrame; i++) {
            sys->step(dt);
        }
        PROFILE_VALUE("ODE steps/frame", (int64_t)m_sim.stepsPerFrame);
    }
    if (sys->usesGpu()) {
        PROF_GPU("GPU Dispatch");
        GPU_TIMER_SCOPE("fractal_compute");
        sys->dispatchCompute(viewportWidth, viewportHeight);
        PROFILE_VALUE("Viewport pixels", (int64_t)(viewportWidth * viewportHeight));
    }
    // Step live sims for PendulumPhaseSpace
    auto* phase = dynamic_cast<PendulumPhaseSpace*>(sys.get());
    if (phase) {
        phase->setCursorPos(viewportMouseX, viewportMouseY);
        phase->stepLiveSims(10, 0.01);
    }
}
```

- [ ] **Step 4: Add Simulation panel to renderUI and dock layout**

In `App::renderUI()`, add the Simulation panel to the dock layout. In the `if (m_firstFrame)` block, add a split from the right side for the sim panel. Replace the dock layout code:

```cpp
    if (m_firstFrame) {
        m_firstFrame = false;
        ImGuiID dockId = ImGui::GetID("MainDockSpace");
        ImGui::DockBuilderRemoveNode(dockId);
        ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockId, ImGui::GetMainViewport()->Size);

        ImGuiID dockLeft, dockCenter;
        ImGui::DockBuilderSplitNode(dockId, ImGuiDir_Left, 0.18f, &dockLeft, &dockCenter);

        ImGuiID dockRight;
        ImGui::DockBuilderSplitNode(dockCenter, ImGuiDir_Right, 0.25f, &dockRight, &dockCenter);

        // Split right: simulation panel (top, large) | info+controls (bottom)
        ImGuiID dockRightTop, dockRightBottom;
        ImGui::DockBuilderSplitNode(dockRight, ImGuiDir_Down, 0.25f, &dockRightBottom, &dockRightTop);

        ImGui::DockBuilderDockWindow("Systems", dockLeft);
        ImGui::DockBuilderDockWindow("Viewport", dockCenter);
        ImGui::DockBuilderDockWindow("Simulation", dockRightTop);
        ImGui::DockBuilderDockWindow("Info", dockRightBottom);
        ImGui::DockBuilderDockWindow("Controls", dockRightBottom);
        ImGui::DockBuilderFinish(dockId);
    }
```

At the end of `renderUI()`, before closing, add the simulation panel call and view menu entry. After `if (m_showInfo) drawInfoPanel();` add:

```cpp
    drawSimulationPanel();
```

In the View menu, add after the Info menu item:

```cpp
            ImGui::MenuItem("Simulation Panel", nullptr, &m_showSimPanel);
```

- [ ] **Step 5: Add drawSimulationPanel and update drawSystemPanel**

Add `drawSimulationPanel` to `src/app.cpp`:

```cpp
void App::drawSimulationPanel() {
    auto* phase = dynamic_cast<PendulumPhaseSpace*>(m_systems[m_currentSystem].get());
    if (!phase) return;
    if (!m_showSimPanel) return;

    ImGui::Begin("Simulation", &m_showSimPanel);
    phase->drawSimPanel();
    ImGui::End();
}
```

In `drawSystemPanel()`, add PendulumPhaseSpace custom UI support. After the ComplexFractal custom UI block, add:

```cpp
    auto* phase = dynamic_cast<PendulumPhaseSpace*>(m_systems[m_currentSystem].get());
    if (phase) {
        ImGui::Separator();
        phase->drawCustomUI();
    }
```

- [ ] **Step 6: Build and verify**

Run: `cmd.exe //c "C:\Users\oliwi\Games\Fractal\dynamic-systems-explorer\build.bat"`
Expected: BUILD SUCCEEDED

- [ ] **Step 7: Commit**

```bash
git add src/app.h src/app.cpp
git commit -m "feat: wire PendulumPhaseSpace into App, replacing DoublePendulum"
```

---

### Task 8: Test and fix

**Files:**
- Possibly modify any of the above files based on test results

- [ ] **Step 1: Run the app and verify phase space renders**

Run: `cd C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer/build && timeout 5 ./DynamicSystemsExplorer.exe 2>&1`

Check stderr for shader compilation errors. If errors appear, fix the GLSL (likely float precision issues similar to the fractal shader fix).

- [ ] **Step 2: Run diagnostic test**

Run: `cd C:/Users/oliwi/Games/Fractal/dynamic-systems-explorer/build && ./tests/diagnostic_test.exe 2>&1`

All existing stages should still pass.

- [ ] **Step 3: Switch to Pendulum Phase Space in the app**

Verify:
- System selector shows "Pendulum Phase Space"
- Phase space map renders with Flip Time measure by default
- All 5 measures render different patterns when switched
- Axis selectors work (try θ₁ vs ω₁)
- Modifier+scroll adjusts non-axis params
- Drag pans, scroll zooms
- Space bar over viewport launches a sim in the Simulation panel
- Multiple space presses accumulate sims with different colors
- Backspace clears all sims
- Pendulum animation and phase trajectory display correctly

- [ ] **Step 4: Fix any issues found and commit**

```bash
git add -A
git commit -m "fix: address issues found during phase space integration testing"
```
