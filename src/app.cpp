#include "app.h"
#include "systems/lorenz.h"
#include "systems/complex_fractal.h"
#include "systems/pendulum_phase_space.h"
#include "systems/island_simulator.h"
#include "systems/medieval_economy.h"
#include "systems/bee_colony.h"
#include "systems/fractal_formula.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <cstring>
#include "profiling/profiling.h"
#include "profiling/gpu_timer.h"

App::App() {}

void App::init() {
    m_systems.push_back(std::make_unique<LorenzSystem>());
    m_systems.push_back(std::make_unique<PendulumPhaseSpace>());
    m_systems.push_back(std::make_unique<IslandSimulator>());
    m_systems.push_back(std::make_unique<MedievalEconomy>());
    m_systems.push_back(std::make_unique<BeeColony>());
    m_systems.push_back(std::make_unique<ComplexFractal>());
    m_currentSystem = 4; // start on bee colony
}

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

void App::renderUI() {
    PROF_SCOPE("App::renderUI");

    // Set up default docking layout on first frame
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

        ImGuiID dockRightTop, dockRightBottom;
        ImGui::DockBuilderSplitNode(dockRight, ImGuiDir_Down, 0.25f, &dockRightBottom, &dockRightTop);

        ImGui::DockBuilderDockWindow("Systems", dockLeft);
        ImGui::DockBuilderDockWindow("Viewport", dockCenter);
        ImGui::DockBuilderDockWindow("Simulation", dockRightTop);
        ImGui::DockBuilderDockWindow("Colony Stats", dockRightTop);
        ImGui::DockBuilderDockWindow("Info", dockRightBottom);
        ImGui::DockBuilderDockWindow("Controls", dockRightBottom);
        ImGui::DockBuilderFinish(dockId);
    }

    // Menu bar
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Export Screenshot", "Ctrl+S")) {
                exportScreenshot(viewportWidth, viewportHeight);
            }
            if (ImGui::MenuItem("Export CSV")) {
                exportCSV();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "Ctrl+Q")) {
                // handled by main loop
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("Systems Panel", nullptr, &m_showSystems);
            ImGui::MenuItem("Controls Panel", nullptr, &m_showControls);
            ImGui::MenuItem("Info Panel", nullptr, &m_showInfo);
            ImGui::MenuItem("Simulation Panel", nullptr, &m_showSimPanel);
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }

    if (m_showSystems) drawSystemPanel();
    drawViewport();
    if (m_showControls) drawControlBar();
    if (m_showInfo) drawInfoPanel();
    drawSimulationPanel();
}

// ── System Panel (left sidebar) ─────────────────────────────

void App::drawSystemPanel() {
    ImGui::SetNextWindowSizeConstraints(ImVec2(280, -1), ImVec2(450, -1));
    ImGui::Begin("Systems", &m_showSystems);

    // System type selector
    auto& sys = m_systems[m_currentSystem];
    if (ImGui::BeginCombo("System", sys->name())) {
        for (int i = 0; i < (int)m_systems.size(); i++) {
            bool selected = (i == m_currentSystem);
            if (ImGui::Selectable(m_systems[i]->name(), selected)) {
                m_currentSystem = i;
                m_sim.running = false;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    // Custom UI for complex fractal (formula, axes, colors)
    auto* fractal = dynamic_cast<ComplexFractal*>(m_systems[m_currentSystem].get());
    if (fractal) {
        ImGui::Separator();
        fractal->drawCustomUI();
    }

    auto* phase = dynamic_cast<PendulumPhaseSpace*>(m_systems[m_currentSystem].get());
    if (phase) {
        ImGui::Separator();
        phase->drawCustomUI();
    }

    auto* island = dynamic_cast<IslandSimulator*>(m_systems[m_currentSystem].get());
    if (island) {
        ImGui::Separator();
        island->drawCustomUI();
    }

    auto* medieval = dynamic_cast<MedievalEconomy*>(m_systems[m_currentSystem].get());
    if (medieval) {
        ImGui::Separator();
        medieval->drawCustomUI();
    }

    auto* beeColony = dynamic_cast<BeeColony*>(m_systems[m_currentSystem].get());
    if (beeColony) {
        ImGui::Separator();
        beeColony->drawCustomUI();
    }

    // Auto-generated parameter sliders
    ImGui::Separator();
    ImGui::Text("Parameters");

    for (auto& p : m_systems[m_currentSystem]->params()) {
        float v = static_cast<float>(p.value);
        bool changed = false;

        // Use logarithmic slider for max_iterations
        if (p.name == "max_iterations") {
            changed = ImGui::SliderFloat(p.name.c_str(), &v, (float)p.min, (float)p.max,
                "%.0f", ImGuiSliderFlags_Logarithmic);
        } else {
            changed = ImGui::SliderFloat(p.name.c_str(), &v, (float)p.min, (float)p.max, "%.4f");
        }

        if (changed) {
            m_systems[m_currentSystem]->setParam(p.name, v);
        }

        if (ImGui::IsItemHovered()) {
            if (!p.tooltip.empty()) {
                ImGui::SetTooltip("%s\n\nValue: %.8f", p.tooltip.c_str(), (double)v);
            } else {
                ImGui::SetTooltip("%s = %.8f", p.name.c_str(), (double)v);
            }
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Reset", ImVec2(-1, 0))) {
        m_systems[m_currentSystem]->reset();
    }

    ImGui::End();
}

// ── Viewport ────────────────────────────────────────────────

void App::drawViewport() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Viewport", nullptr,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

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

    auto& sys = m_systems[m_currentSystem];

    if (sys->usesGpu()) {
        auto tex = (ImTextureID)(intptr_t)sys->getTexture();
        if (tex) {
            ImGui::Image(tex, size, ImVec2(0, 1), ImVec2(1, 0));
        }
    } else {
        auto& traj = sys->trajectory();
        if (!traj.empty() && ImPlot::BeginPlot("##phase", size,
            ImPlotFlags_Equal | ImPlotFlags_NoLegend))
        {
            ImPlot::SetupAxes("X", "Y");

            static std::vector<double> xs, ys;
            xs.resize(traj.size()); ys.resize(traj.size());
            for (size_t i = 0; i < traj.size(); i++) {
                xs[i] = traj[i].x;
                ys[i] = traj[i].y;
            }

            ImPlot::PushStyleColor(ImPlotCol_Line, ImVec4(0.2f, 0.8f, 1.0f, 0.9f));
            ImPlot::PlotLine("trajectory", xs.data(), ys.data(), (int)traj.size());
            ImPlot::PopStyleColor();

            ImPlot::EndPlot();
        }
    }

    ImGui::End();
    ImGui::PopStyleVar();
}

// ── Control Bar ─────────────────────────────────────────────

void App::drawControlBar() {
    ImGui::Begin("Controls", &m_showControls, ImGuiWindowFlags_AlwaysAutoResize);

    auto& sys = m_systems[m_currentSystem];

    if (!sys->usesGpu()) {
        // Simulation controls (only for ODE systems)
        if (ImGui::Button(m_sim.running ? "  Pause  " : "  Play  ")) {
            m_sim.running = !m_sim.running;
        }
        ImGui::SameLine();
        if (ImGui::Button("Step")) {
            sys->step(m_sim.dt * m_sim.speed);
        }
        ImGui::SameLine();

        float speed = static_cast<float>(m_sim.speed);
        ImGui::SetNextItemWidth(150);
        if (ImGui::SliderFloat("Speed", &speed, 0.1f, 10.0f, "%.1fx")) {
            m_sim.speed = speed;
        }

        int steps = m_sim.stepsPerFrame;
        ImGui::SetNextItemWidth(150);
        if (ImGui::SliderInt("Steps/Frame", &steps, 1, 100)) {
            m_sim.stepsPerFrame = steps;
        }
    }

    // Export
    ImGui::Separator();
    if (ImGui::Button("Screenshot (PNG)")) {
        exportScreenshot(viewportWidth, viewportHeight);
    }
    if (!sys->usesGpu()) {
        ImGui::SameLine();
        if (ImGui::Button("Export Trajectory (CSV)")) {
            exportCSV();
        }
    }

    ImGui::End();
}

// ── Info Panel ──────────────────────────────────────────────

void App::drawInfoPanel() {
    ImGui::Begin("Info", &m_showInfo, ImGuiWindowFlags_AlwaysAutoResize);

    auto& sys = m_systems[m_currentSystem];

    ImGui::Text("System: %s", sys->name());
    ImGui::Text("Viewport: %d x %d", viewportWidth, viewportHeight);

    if (!sys->usesGpu()) {
        ImGui::Text("Trajectory points: %zu", sys->trajectory().size());
        ImGui::Text("Simulation: %s", m_sim.running ? "running" : "paused");
    }

    auto* fractal = dynamic_cast<ComplexFractal*>(sys.get());
    if (fractal) {
        ImGui::Separator();
        ImGui::Text("Formula: %s", fractal->currentFormula().name.c_str());

        auto& vars = fractal->allVars();
        ImGui::Text("X axis: %s", vars[fractal->axisX()].label.c_str());
        ImGui::Text("Y axis: %s", vars[fractal->axisY()].label.c_str());

        if (!fractal->lastError().empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
            ImGui::TextWrapped("Error: %s", fractal->lastError().c_str());
            ImGui::PopStyleColor();
        }
    }

    ImGui::Separator();
    ImGui::Text("%.1f FPS", ImGui::GetIO().Framerate);

    ImGui::End();
}

// ── Simulation Panel ────────────────────────────────────────

void App::drawSimulationPanel() {
    // Pendulum sim panel
    auto* phase = dynamic_cast<PendulumPhaseSpace*>(m_systems[m_currentSystem].get());
    if (phase && m_showSimPanel) {
        ImGui::Begin("Simulation", &m_showSimPanel);
        phase->drawSimPanel();
        ImGui::End();
        return;
    }

    // Bee colony stats panel
    auto* bees = dynamic_cast<BeeColony*>(m_systems[m_currentSystem].get());
    if (bees && m_showSimPanel) {
        ImGui::Begin("Colony Stats", &m_showSimPanel);
        bees->drawStatsPanel();
        ImGui::End();
        return;
    }
}

// ── Input forwarding ────────────────────────────────────────

void App::handleScroll(double xoff, double yoff, bool ctrl, bool shift, bool alt) {
    m_systems[m_currentSystem]->onScroll(xoff, yoff, ctrl, shift, alt);
}

void App::handleMouseDrag(double dx, double dy) {
    m_systems[m_currentSystem]->onDrag(dx, dy);
}

void App::handleKeyPress(int key) {
    m_systems[m_currentSystem]->onKeyPress(key);
}

// ── Export stubs ────────────────────────────────────────────

void App::exportScreenshot(int w, int h) {
    // TODO: glReadPixels + stb_image_write
}

void App::exportCSV() {
    // TODO: dump trajectory
}