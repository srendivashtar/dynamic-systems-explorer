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
