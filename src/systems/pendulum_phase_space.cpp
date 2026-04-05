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

// == Variables ==============================================================

// Build the variable list dynamically based on number of pendulums N.
// Layout: theta[0..N-1], omega[0..N-1], L[0..N-1], m[0..N-1], gravity
// Total: 4*N + 1 variables.
static std::vector<PhaseVarState> makeVars(int N) {
    const double PI = 3.14159265358979323846;
    std::vector<PhaseVarState> vars;

    // theta[0..N-1]
    for (int i = 0; i < N; i++) {
        std::string idx = std::to_string(i);
        std::string id = "theta" + idx;
        std::string label = "theta" + idx;
        double def = (i == 0) ? 2.0 : 2.5; // match original defaults for i=0,1
        if (i >= 2) def = 1.5;
        vars.push_back({id, label, def, -PI, PI,
            "Initial angle of segment " + idx + " (radians). 0=down, pi=up."});
    }
    // omega[0..N-1]
    for (int i = 0; i < N; i++) {
        std::string idx = std::to_string(i);
        std::string id = "omega" + idx;
        std::string label = "omega" + idx;
        vars.push_back({id, label, 0.0, -10.0, 10.0,
            "Initial angular velocity of segment " + idx + " (rad/s)."});
    }
    // L[0..N-1]
    for (int i = 0; i < N; i++) {
        std::string idx = std::to_string(i);
        std::string id = "L" + idx;
        std::string label = "L" + idx;
        vars.push_back({id, label, 1.0, 0.1, 3.0,
            "Length of segment " + idx + "."});
    }
    // m[0..N-1]
    for (int i = 0; i < N; i++) {
        std::string idx = std::to_string(i);
        std::string id = "m" + idx;
        std::string label = "m" + idx;
        vars.push_back({id, label, 1.0, 0.1, 10.0,
            "Mass of bob " + idx + "."});
    }
    // gravity
    vars.push_back({"gravity", "g", 9.81, 0.1, 20.0,
        "Gravitational acceleration. Lower values make the system swing more slowly."});

    return vars;
}

// == Constructor / Destructor ===============================================

PendulumPhaseSpace::PendulumPhaseSpace() {
    rebuildVars();
    m_centerX = 0.0;
    m_centerY = 0.0;
    rebuildSliders();
}

PendulumPhaseSpace::~PendulumPhaseSpace() {
    if (m_texture) glDeleteTextures(1, &m_texture);
    // Delete all pre-compiled programs
    for (int n = 1; n <= MAX_PENDULUM_SEGMENTS; n++) {
        if (m_precompiledPrograms[n]) glDeleteProgram(m_precompiledPrograms[n]);
    }
    // m_computeProgram points to one of the precompiled ones, already deleted above
}

void PendulumPhaseSpace::rebuildVars() {
    m_allVars = makeVars(m_numPendulums);
    // Ensure axis indices are valid
    if (m_axisX >= (int)m_allVars.size()) m_axisX = 0;
    if (m_axisY >= (int)m_allVars.size()) m_axisY = std::min(1, (int)m_allVars.size() - 1);
    if (m_axisX == m_axisY && (int)m_allVars.size() > 1) {
        m_axisY = (m_axisX == 0) ? 1 : 0;
    }
}

void PendulumPhaseSpace::rebuildSliders() {
    m_sliderParams.clear();
    for (int i = 0; i < (int)m_allVars.size(); i++) {
        if (i == m_axisX || i == m_axisY) continue;
        auto& v = m_allVars[i];
        m_sliderParams.push_back({v.id, v.min, v.max, v.value, v.value, v.tooltip});
    }
    m_sliderParams.push_back({"max_steps", 100, 10000, (double)m_maxSteps, (double)m_maxSteps,
        "Number of RK4 integration steps per pixel. More steps = finer detail but slower rendering."});
}

std::vector<std::string> PendulumPhaseSpace::varUniformNames() const {
    std::vector<std::string> names;
    for (auto& v : m_allVars) names.push_back(v.id);
    return names;
}

// == Axis config ============================================================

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

// == Parameters =============================================================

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
    m_numPendulums = 2;
    m_axisX = 0; m_axisY = 1;
    rebuildVars();
    m_centerX = 0.0; m_centerY = 0.0;
    m_zoom = 1.0;
    m_maxSteps = 1000;
    m_measure = 0;
    m_liveSims.clear();
    rebuildSliders();
    m_shaderDirty = true;
    m_dirty = true;
}

// == GPU texture ============================================================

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

// == Interaction ============================================================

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

// == Key handling ===========================================================

void PendulumPhaseSpace::onKeyPress(int key) {
    if (key == GLFW_KEY_SPACE) {
        // Launch a new live sim at cursor position
        if ((int)m_liveSims.size() >= MAX_LIVE_SIMS) {
            m_liveSims.erase(m_liveSims.begin());
        }
        LiveSim sim;
        sim.N = m_numPendulums;

        // Zero-init arrays
        for (int i = 0; i < MAX_PENDULUM_SEGMENTS; i++) {
            sim.theta[i] = 0.0;
            sim.omega[i] = 0.0;
            sim.L[i] = 1.0;
            sim.m[i] = 1.0;
        }

        // Fill from current variable values
        // Variable layout: theta[0..N-1], omega[0..N-1], L[0..N-1], m[0..N-1], gravity
        int N = m_numPendulums;
        for (int i = 0; i < N; i++) sim.theta[i] = m_allVars[i].value;
        for (int i = 0; i < N; i++) sim.omega[i] = m_allVars[N + i].value;
        for (int i = 0; i < N; i++) sim.L[i]     = m_allVars[2*N + i].value;
        for (int i = 0; i < N; i++) sim.m[i]     = m_allVars[3*N + i].value;
        sim.g = m_allVars[4*N].value;

        // Override axis variables with cursor position
        double axisValX = cursorToAxisX(m_cursorNormX);
        double axisValY = cursorToAxisY(m_cursorNormY);

        // Build pointer array to all sim variables in the same order as m_allVars
        std::vector<double*> vars;
        for (int i = 0; i < N; i++) vars.push_back(&sim.theta[i]);
        for (int i = 0; i < N; i++) vars.push_back(&sim.omega[i]);
        for (int i = 0; i < N; i++) vars.push_back(&sim.L[i]);
        for (int i = 0; i < N; i++) vars.push_back(&sim.m[i]);
        vars.push_back(&sim.g);

        *vars[m_axisX] = axisValX;
        *vars[m_axisY] = axisValY;
        sim.color = SIM_COLORS[m_liveSims.size() % MAX_LIVE_SIMS];
        m_liveSims.push_back(sim);
    } else if (key == GLFW_KEY_BACKSPACE) {
        m_liveSims.clear();
    }
}

// == Live simulation (CPU RK4) — General N-pendulum ==========================

// Compute angular accelerations for the general N-pendulum using the
// mass matrix formulation:
//   M[i][j] = sum(k=max(i,j)..N-1) m[k] * L[i] * L[j] * cos(theta[i] - theta[j])
//   F[i] = -sum(j=0..N-1) sum(k=max(i,j)..N-1) m[k] * L[i] * L[j] * omega[j]^2 * sin(theta[i] - theta[j])
//           - sum(k=i..N-1) m[k] * g * L[i] * sin(theta[i])
// Then solve M * alpha = F via Gaussian elimination.
static void computeAccelerations(int N, const double* theta, const double* omega,
                                  const double* Len, const double* mass, double g,
                                  double* alpha) {
    // Build mass matrix M and force vector F
    double M[MAX_PENDULUM_SEGMENTS][MAX_PENDULUM_SEGMENTS];
    double F[MAX_PENDULUM_SEGMENTS];

    for (int i = 0; i < N; i++) {
        F[i] = 0.0;
        for (int j = 0; j < N; j++) {
            double mSum = 0.0;
            int kStart = (i > j) ? i : j;
            for (int k = kStart; k < N; k++) mSum += mass[k];
            M[i][j] = mSum * Len[i] * Len[j] * cos(theta[i] - theta[j]);
            // Coriolis/centripetal force term
            F[i] -= mSum * Len[i] * Len[j] * omega[j] * omega[j] * sin(theta[i] - theta[j]);
        }
        // Gravity term
        double mSumG = 0.0;
        for (int k = i; k < N; k++) mSumG += mass[k];
        F[i] -= mSumG * g * Len[i] * sin(theta[i]);
    }

    // Gaussian elimination with partial pivoting to solve M * alpha = F
    // Work on augmented matrix [M | F]
    double aug[MAX_PENDULUM_SEGMENTS][MAX_PENDULUM_SEGMENTS + 1];
    for (int i = 0; i < N; i++) {
        for (int j = 0; j < N; j++) aug[i][j] = M[i][j];
        aug[i][N] = F[i];
    }

    for (int col = 0; col < N; col++) {
        // Partial pivoting
        int maxRow = col;
        double maxVal = std::abs(aug[col][col]);
        for (int row = col + 1; row < N; row++) {
            if (std::abs(aug[row][col]) > maxVal) {
                maxVal = std::abs(aug[row][col]);
                maxRow = row;
            }
        }
        if (maxRow != col) {
            for (int j = 0; j <= N; j++) std::swap(aug[col][j], aug[maxRow][j]);
        }
        // Eliminate
        double pivot = aug[col][col];
        if (std::abs(pivot) < 1e-30) pivot = 1e-30; // avoid division by zero
        for (int row = col + 1; row < N; row++) {
            double factor = aug[row][col] / pivot;
            for (int j = col; j <= N; j++) aug[row][j] -= factor * aug[col][j];
        }
    }

    // Back-substitution
    for (int i = N - 1; i >= 0; i--) {
        alpha[i] = aug[i][N];
        for (int j = i + 1; j < N; j++) alpha[i] -= aug[i][j] * alpha[j];
        double diag = aug[i][i];
        if (std::abs(diag) < 1e-30) diag = 1e-30;
        alpha[i] /= diag;
    }
}

void PendulumPhaseSpace::rk4Step(LiveSim& s, double dt) {
    int N = s.N;

    // State: theta[0..N-1], omega[0..N-1]  (2N values)
    double st_theta[MAX_PENDULUM_SEGMENTS], st_omega[MAX_PENDULUM_SEGMENTS];
    double k1_t[MAX_PENDULUM_SEGMENTS], k1_w[MAX_PENDULUM_SEGMENTS];
    double k2_t[MAX_PENDULUM_SEGMENTS], k2_w[MAX_PENDULUM_SEGMENTS];
    double k3_t[MAX_PENDULUM_SEGMENTS], k3_w[MAX_PENDULUM_SEGMENTS];
    double k4_t[MAX_PENDULUM_SEGMENTS], k4_w[MAX_PENDULUM_SEGMENTS];
    double tmp_theta[MAX_PENDULUM_SEGMENTS], tmp_omega[MAX_PENDULUM_SEGMENTS];
    double alpha[MAX_PENDULUM_SEGMENTS];

    for (int i = 0; i < N; i++) { st_theta[i] = s.theta[i]; st_omega[i] = s.omega[i]; }

    // k1
    computeAccelerations(N, st_theta, st_omega, s.L, s.m, s.g, alpha);
    for (int i = 0; i < N; i++) { k1_t[i] = st_omega[i]; k1_w[i] = alpha[i]; }

    // k2
    for (int i = 0; i < N; i++) {
        tmp_theta[i] = st_theta[i] + 0.5 * dt * k1_t[i];
        tmp_omega[i] = st_omega[i] + 0.5 * dt * k1_w[i];
    }
    computeAccelerations(N, tmp_theta, tmp_omega, s.L, s.m, s.g, alpha);
    for (int i = 0; i < N; i++) { k2_t[i] = tmp_omega[i]; k2_w[i] = alpha[i]; }

    // k3
    for (int i = 0; i < N; i++) {
        tmp_theta[i] = st_theta[i] + 0.5 * dt * k2_t[i];
        tmp_omega[i] = st_omega[i] + 0.5 * dt * k2_w[i];
    }
    computeAccelerations(N, tmp_theta, tmp_omega, s.L, s.m, s.g, alpha);
    for (int i = 0; i < N; i++) { k3_t[i] = tmp_omega[i]; k3_w[i] = alpha[i]; }

    // k4
    for (int i = 0; i < N; i++) {
        tmp_theta[i] = st_theta[i] + dt * k3_t[i];
        tmp_omega[i] = st_omega[i] + dt * k3_w[i];
    }
    computeAccelerations(N, tmp_theta, tmp_omega, s.L, s.m, s.g, alpha);
    for (int i = 0; i < N; i++) { k4_t[i] = tmp_omega[i]; k4_w[i] = alpha[i]; }

    // Combine
    for (int i = 0; i < N; i++) {
        s.theta[i] = st_theta[i] + dt * (k1_t[i] + 2.0*k2_t[i] + 2.0*k3_t[i] + k4_t[i]) / 6.0;
        s.omega[i] = st_omega[i] + dt * (k1_w[i] + 2.0*k2_w[i] + 2.0*k3_w[i] + k4_w[i]) / 6.0;
    }
}

glm::dvec2 PendulumPhaseSpace::tipPosition(const LiveSim& s) {
    // Position of the Nth bob: sum of all segments
    double x = 0.0, y = 0.0;
    for (int i = 0; i < s.N; i++) {
        x += s.L[i] * sin(s.theta[i]);
        y -= s.L[i] * cos(s.theta[i]);
    }
    return {x, y};
}

void PendulumPhaseSpace::stepLiveSims(int stepsPerFrame, double dt) {
    for (auto& sim : m_liveSims) {
        for (int i = 0; i < stepsPerFrame; i++) {
            rk4Step(sim, dt);
        }
        sim.tipTrace.push_back(tipPosition(sim));
        if (sim.tipTrace.size() > 5000) sim.tipTrace.erase(sim.tipTrace.begin());
        // Phase trace uses the first two state variables (theta[0] and theta[1] or omega[0])
        double px = sim.theta[0];
        double py = (sim.N > 1) ? sim.theta[1] : sim.omega[0];
        sim.phaseTrace.push_back({px, py});
        if (sim.phaseTrace.size() > 5000) sim.phaseTrace.erase(sim.phaseTrace.begin());
    }
}

// == Shader generation ======================================================

std::string PendulumPhaseSpace::buildShaderSource() {
    int N = m_numPendulums;
    std::ostringstream s;

    s << "#version 430\n\n";
    s << "layout(local_size_x = 16, local_size_y = 16) in;\n";
    s << "layout(rgba32f, binding = 0) uniform image2D outTex;\n\n";

    // Variable uniforms: theta0..N-1, omega0..N-1, L0..N-1, m0..N-1, gravity
    auto names = varUniformNames();
    for (auto& v : names) {
        s << "uniform float " << v << ";\n";
    }
    s << "\n";
    s << "uniform int u_axis_x;\n";
    s << "uniform int u_axis_y;\n";
    s << "uniform vec2 u_center;\n";
    s << "uniform vec2 u_range;\n";
    s << "uniform vec2 u_axis_min;\n";
    s << "uniform float u_zoom;\n";
    s << "uniform int u_max_steps;\n";
    s << "uniform int u_measure;\n";
    s << "uniform float u_dt;\n";
    s << "uniform ivec2 u_resolution;\n";
    s << "uniform int u_num_pendulums;\n";
    s << "layout(binding = 1) uniform sampler1D u_colormap;\n\n";

    // Emit the total number of variables for this N
    int numVars = 4 * N + 1;
    s << "const int NUM_VARS = " << numVars << ";\n";
    s << "const int NP = " << N << ";\n\n";

    // -----------------------------------------------------------------------
    // General N-pendulum physics in GLSL
    // -----------------------------------------------------------------------

    s << R"(
// N-pendulum state: theta[0..NP-1] and omega[0..NP-1]
struct State {
    float theta[NP];
    float omega[NP];
};

const float PI = 3.14159265;
)" R"(
// Compute angular accelerations using the mass matrix formulation.
// M[i][j] = sum(k=max(i,j)..N-1) m[k]*L[i]*L[j]*cos(theta[i]-theta[j])
// F[i] = -sum_j sum(k=max(i,j)..N-1) m[k]*L[i]*L[j]*omega[j]^2*sin(theta[i]-theta[j])
//         - sum(k=i..N-1) m[k]*g*L[i]*sin(theta[i])
// Solve M * alpha = F via Gaussian elimination.
void computeAccel(in State st, in float L[NP], in float mass[NP], float g,
                  out float alpha[NP]) {
    // Build mass matrix and force vector
    float M[NP][NP];
    float F[NP];
)" R"(
    for (int i = 0; i < NP; i++) {
        F[i] = 0.0;
        for (int j = 0; j < NP; j++) {
            float mSum = 0.0;
            int kStart = max(i, j);
            for (int k = kStart; k < NP; k++) mSum += mass[k];
            float dth = st.theta[i] - st.theta[j];
            M[i][j] = mSum * L[i] * L[j] * cos(dth);
            F[i] -= mSum * L[i] * L[j] * st.omega[j] * st.omega[j] * sin(dth);
        }
        // Gravity term
        float mSumG = 0.0;
        for (int k = i; k < NP; k++) mSumG += mass[k];
        F[i] -= mSumG * g * L[i] * sin(st.theta[i]);
    }
)" R"(
    // Gaussian elimination with partial pivoting on [M | F]
    // We store the augmented row in M plus F as a separate column.
    for (int col = 0; col < NP; col++) {
        // Partial pivot
        int maxRow = col;
        float maxVal = abs(M[col][col]);
        for (int row = col + 1; row < NP; row++) {
            if (abs(M[row][col]) > maxVal) {
                maxVal = abs(M[row][col]);
                maxRow = row;
            }
        }
        if (maxRow != col) {
            for (int j = 0; j < NP; j++) {
                float tmp = M[col][j]; M[col][j] = M[maxRow][j]; M[maxRow][j] = tmp;
            }
            float tmp = F[col]; F[col] = F[maxRow]; F[maxRow] = tmp;
        }
)" R"(
        float pivot = M[col][col];
        if (abs(pivot) < 1e-20) pivot = 1e-20;
        for (int row = col + 1; row < NP; row++) {
            float factor = M[row][col] / pivot;
            for (int j = col; j < NP; j++) M[row][j] -= factor * M[col][j];
            F[row] -= factor * F[col];
        }
    }
    // Back-substitution
    for (int i = NP - 1; i >= 0; i--) {
        alpha[i] = F[i];
        for (int j = i + 1; j < NP; j++) alpha[i] -= M[i][j] * alpha[j];
        float diag = M[i][i];
        if (abs(diag) < 1e-20) diag = 1e-20;
        alpha[i] /= diag;
    }
}
)" R"(
// RK4 integrator for general N-pendulum
State rk4(State st, float L[NP], float mass[NP], float g, float dt) {
    float alpha[NP];
    float kt[NP], kw[NP];
    State tmp;
    // Arrays to accumulate weighted sum of k-values
    float sumT[NP], sumW[NP];
    for (int i = 0; i < NP; i++) { sumT[i] = 0.0; sumW[i] = 0.0; }

    // k1
    computeAccel(st, L, mass, g, alpha);
    for (int i = 0; i < NP; i++) { kt[i] = st.omega[i]; kw[i] = alpha[i]; }
    for (int i = 0; i < NP; i++) { sumT[i] += kt[i]; sumW[i] += kw[i]; }
    for (int i = 0; i < NP; i++) {
        tmp.theta[i] = st.theta[i] + 0.5 * dt * kt[i];
        tmp.omega[i] = st.omega[i] + 0.5 * dt * kw[i];
    }

    // k2
    computeAccel(tmp, L, mass, g, alpha);
    for (int i = 0; i < NP; i++) { kt[i] = tmp.omega[i]; kw[i] = alpha[i]; }
    for (int i = 0; i < NP; i++) { sumT[i] += 2.0 * kt[i]; sumW[i] += 2.0 * kw[i]; }
    for (int i = 0; i < NP; i++) {
        tmp.theta[i] = st.theta[i] + 0.5 * dt * kt[i];
        tmp.omega[i] = st.omega[i] + 0.5 * dt * kw[i];
    }
)" R"(
    // k3
    computeAccel(tmp, L, mass, g, alpha);
    for (int i = 0; i < NP; i++) { kt[i] = tmp.omega[i]; kw[i] = alpha[i]; }
    for (int i = 0; i < NP; i++) { sumT[i] += 2.0 * kt[i]; sumW[i] += 2.0 * kw[i]; }
    for (int i = 0; i < NP; i++) {
        tmp.theta[i] = st.theta[i] + dt * kt[i];
        tmp.omega[i] = st.omega[i] + dt * kw[i];
    }

    // k4
    computeAccel(tmp, L, mass, g, alpha);
    for (int i = 0; i < NP; i++) { kt[i] = tmp.omega[i]; kw[i] = alpha[i]; }
    for (int i = 0; i < NP; i++) { sumT[i] += kt[i]; sumW[i] += kw[i]; }

    // Combine
    State result;
    for (int i = 0; i < NP; i++) {
        result.theta[i] = st.theta[i] + dt * sumT[i] / 6.0;
        result.omega[i] = st.omega[i] + dt * sumW[i] / 6.0;
    }
    return result;
}
)" R"(
// Total energy of the N-pendulum system
float energy(State st, float L[NP], float mass[NP], float g) {
    // Positions of each bob (cumulative)
    float px[NP], py[NP];
    px[0] = L[0] * sin(st.theta[0]);
    py[0] = -L[0] * cos(st.theta[0]);
    for (int i = 1; i < NP; i++) {
        px[i] = px[i-1] + L[i] * sin(st.theta[i]);
        py[i] = py[i-1] - L[i] * cos(st.theta[i]);
    }
    // Velocities of each bob (cumulative)
    float vx[NP], vy[NP];
    vx[0] = L[0] * st.omega[0] * cos(st.theta[0]);
    vy[0] = L[0] * st.omega[0] * sin(st.theta[0]);
    for (int i = 1; i < NP; i++) {
        vx[i] = vx[i-1] + L[i] * st.omega[i] * cos(st.theta[i]);
        vy[i] = vy[i-1] + L[i] * st.omega[i] * sin(st.theta[i]);
    }
    float T = 0.0, V = 0.0;
    for (int i = 0; i < NP; i++) {
        T += 0.5 * mass[i] * (vx[i]*vx[i] + vy[i]*vy[i]);
        V += mass[i] * g * py[i];  // py is negative when below pivot
    }
    return T + V;
}
)";

    // Main function — stability measures adapted for N pendulums
    s << R"(
void main() {
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (px.x >= u_resolution.x || px.y >= u_resolution.y) return;

    // Map pixel to axis values
    float ax = u_center.x + (float(px.x)/float(u_resolution.x) - 0.5) * u_range.x / u_zoom;
    float ay = u_center.y + (float(px.y)/float(u_resolution.y) - 0.5) * u_range.y / u_zoom;

    // Wrap into physical axis range for seamless tiling
    ax = u_axis_min.x + mod(ax - u_axis_min.x, u_range.x);
    ay = u_axis_min.y + mod(ay - u_axis_min.y, u_range.y);

    // Build variable array from uniforms
    float vars[NUM_VARS];
)";

    // Assign uniform values into the vars array
    for (int i = 0; i < numVars; i++) {
        s << "    vars[" << i << "] = " << names[i] << ";\n";
    }

    s << R"(
    vars[u_axis_x] = ax;
    vars[u_axis_y] = ay;

    // Unpack into State + parameters
    State st;
    float pL[NP], pm[NP];
    for (int i = 0; i < NP; i++) st.theta[i] = vars[i];
    for (int i = 0; i < NP; i++) st.omega[i] = vars[NP + i];
    for (int i = 0; i < NP; i++) pL[i] = vars[2*NP + i];
    for (int i = 0; i < NP; i++) pm[i] = vars[3*NP + i];
    float pg = vars[4*NP];

    float result = 0.0;
)" R"(
    if (u_measure == 0) {
        // Flip time: any |theta[i]| > pi
        for (int i = 0; i < u_max_steps; i++) {
            st = rk4(st, pL, pm, pg, u_dt);
            bool flipped = false;
            for (int j = 0; j < NP; j++) {
                if (abs(st.theta[j]) > PI) { flipped = true; break; }
            }
            if (flipped) {
                result = float(i) / float(u_max_steps);
                break;
            }
            if (i == u_max_steps - 1) result = 1.0;
        }
)" R"(
    } else if (u_measure == 1) {
        // Lyapunov exponent: perturb theta[0], measure 2N-dimensional divergence
        float eps = 1e-5;
        State st2 = st;
        st2.theta[0] += eps;
        float lyap = 0.0;
        int count = 0;
        for (int i = 0; i < u_max_steps; i++) {
            st  = rk4(st,  pL, pm, pg, u_dt);
            st2 = rk4(st2, pL, pm, pg, u_dt);
            if ((i + 1) % 10 == 0) {
                float d = 0.0;
                for (int j = 0; j < NP; j++) {
                    float dth = st2.theta[j] - st.theta[j];
                    float dw  = st2.omega[j] - st.omega[j];
                    d += dth*dth + dw*dw;
                }
                d = sqrt(d);
                if (d > 0.0) {
                    lyap += log(d / eps);
                    count++;
                    float scale = eps / d;
                    for (int j = 0; j < NP; j++) {
                        st2.theta[j] = st.theta[j] + (st2.theta[j] - st.theta[j]) * scale;
                        st2.omega[j] = st.omega[j] + (st2.omega[j] - st.omega[j]) * scale;
                    }
                }
            }
        }
        float exponent = count > 0 ? lyap / (float(count) * 10.0 * u_dt) : 0.0;
        result = clamp(exponent / 10.0 + 0.5, 0.0, 1.0);
)" R"(
    } else if (u_measure == 2) {
        // Energy variation
        float E0 = energy(st, pL, pm, pg);
        float maxVar = 0.0;
        for (int i = 0; i < u_max_steps; i++) {
            st = rk4(st, pL, pm, pg, u_dt);
            float E = energy(st, pL, pm, pg);
            float v = abs(E - E0) / max(abs(E0), 1e-10);
            maxVar = max(maxVar, v);
        }
        float logVar = log(max(maxVar, 1e-10)) / log(10.0);
        result = clamp((logVar + 10.0) / 12.0, 0.0, 1.0);
)" R"(
    } else if (u_measure == 3) {
        // Final angular velocity: sum of |omega[i]|
        for (int i = 0; i < u_max_steps; i++) {
            st = rk4(st, pL, pm, pg, u_dt);
        }
        float totalW = 0.0;
        for (int j = 0; j < NP; j++) totalW += abs(st.omega[j]);
        result = clamp(totalW / 20.0, 0.0, 1.0);
)" R"(
    } else if (u_measure == 4) {
        // Periodicity: 2N-dimensional return distance
        float initTheta[NP], initOmega[NP];
        for (int j = 0; j < NP; j++) { initTheta[j] = st.theta[j]; initOmega[j] = st.omega[j]; }
        float minDist = 1e10;
        int skip = u_max_steps / 10;
        for (int i = 0; i < u_max_steps; i++) {
            st = rk4(st, pL, pm, pg, u_dt);
            if (i > skip) {
                float d = 0.0;
                for (int j = 0; j < NP; j++) {
                    float dth = st.theta[j] - initTheta[j];
                    float dw  = st.omega[j] - initOmega[j];
                    d += dth*dth + dw*dw;
                }
                d = sqrt(d);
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

// == Shader compile & dispatch ==============================================

void PendulumPhaseSpace::recompileShader() {
    if (!m_shaderDirty) return;
    m_shaderDirty = false;

    // Pre-compile all N=1..MAX on first call
    if (!m_precompiled) {
        m_precompiled = true;
        int savedN = m_numPendulums;
        for (int n = 1; n <= MAX_PENDULUM_SEGMENTS; n++) {
            m_numPendulums = n;
            std::string src = buildShaderSource();
            const char* c = src.c_str();
            GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
            glShaderSource(sh, 1, &c, nullptr);
            glCompileShader(sh);
            int ok;
            glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
            if (ok) {
                GLuint prog = glCreateProgram();
                glAttachShader(prog, sh);
                glLinkProgram(prog);
                glDeleteShader(sh);
                glGetProgramiv(prog, GL_LINK_STATUS, &ok);
                if (ok) {
                    m_precompiledPrograms[n] = prog;
                } else {
                    glDeleteProgram(prog);
                }
            } else {
                char buf[4096];
                glGetShaderInfoLog(sh, sizeof(buf), nullptr, buf);
                std::cerr << "[PendulumPhaseSpace] N=" << n << " compile error:\n" << buf << "\n";
                glDeleteShader(sh);
            }
        }
        m_numPendulums = savedN;
    }

    // Use pre-compiled program for current N
    int N = m_numPendulums;
    if (N >= 1 && N <= MAX_PENDULUM_SEGMENTS && m_precompiledPrograms[N]) {
        m_computeProgram = m_precompiledPrograms[N];
        m_lastError.clear();
        m_dirty = true;
        return;
    }

    // Fallback: compile on demand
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
        m_colormap.select(2); // Inferno — vivid, no grey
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
    glUniform2f(glGetUniformLocation(m_computeProgram, "u_axis_min"),
                (float)m_allVars[m_axisX].min, (float)m_allVars[m_axisY].min);
    glUniform1f(glGetUniformLocation(m_computeProgram, "u_zoom"), (float)m_zoom);
    glUniform1i(glGetUniformLocation(m_computeProgram, "u_max_steps"), m_maxSteps);
    glUniform1i(glGetUniformLocation(m_computeProgram, "u_measure"), m_measure);
    glUniform1f(glGetUniformLocation(m_computeProgram, "u_dt"), m_dt);
    glUniform2i(glGetUniformLocation(m_computeProgram, "u_resolution"), w, h);
    glUniform1i(glGetUniformLocation(m_computeProgram, "u_num_pendulums"), m_numPendulums);

    glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    glActiveTexture(GL_TEXTURE0);
    m_dirty = false;
}

// == Custom UI ==============================================================

void PendulumPhaseSpace::drawCustomUI() {
    // Number of pendulums slider
    int np = m_numPendulums;
    if (ImGui::SliderInt("Pendulums", &np, 1, MAX_PENDULUM_SEGMENTS)) {
        if (np != m_numPendulums) {
            m_numPendulums = np;
            // Choose sensible default axes
            if (m_numPendulums == 1) {
                m_axisX = 0; // theta[0]
                m_axisY = 1; // omega[0]
            } else {
                m_axisX = 0; // theta[0]
                m_axisY = 1; // theta[1]
            }
            rebuildVars();
            m_centerX = m_allVars[m_axisX].value;
            m_centerY = m_allVars[m_axisY].value;
            rebuildSliders();
            m_liveSims.clear();
            m_shaderDirty = true;
            m_dirty = true;
        }
    }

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

void PendulumPhaseSpace::drawSimPanel() {
    if (m_liveSims.empty()) {
        ImGui::TextDisabled("Hover viewport and press Space to launch a simulation");
        return;
    }

    float panelH = ImGui::GetContentRegionAvail().y;
    float halfH = panelH * 0.5f;

    // == Top half: Physical pendulum animation ==========================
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
        // Scale: fit total pendulum length into canvas
        float maxLen = 0;
        for (auto& sim : m_liveSims) {
            float totalL = 0;
            for (int i = 0; i < sim.N; i++) totalL += (float)sim.L[i];
            maxLen = std::max(maxLen, totalL);
        }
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

            // Draw N-segment pendulum
            float prevX = cx, prevY = cy;
            for (int seg = 0; seg < sim.N; seg++) {
                // Absolute angle for each segment
                float jx = prevX + (float)(sim.L[seg] * sin(sim.theta[seg])) * scale;
                float jy = prevY + (float)(sim.L[seg] * cos(sim.theta[seg])) * scale;
                draw->AddLine(ImVec2(prevX, prevY), ImVec2(jx, jy), sim.color, 2.0f);
                float bobSize = (seg == sim.N - 1) ? 5.0f : 4.0f;
                if (seg == 0) {
                    draw->AddCircleFilled(ImVec2(prevX, prevY), 3, IM_COL32(200, 200, 200, 255));
                }
                draw->AddCircleFilled(ImVec2(jx, jy), bobSize, sim.color);
                prevX = jx;
                prevY = jy;
            }
        }

        ImGui::Dummy(canvasSize);
    }

    ImGui::Separator();

    // == Bottom half: Phase trajectory ==================================
    {
        ImVec2 plotSize(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
        if (ImPlot::BeginPlot("##phase_traj", plotSize, ImPlotFlags_Equal)) {
            const char* xLabel = m_allVars[m_axisX].label.c_str();
            const char* yLabel = m_allVars[m_axisY].label.c_str();
            ImPlot::SetupAxes(xLabel, yLabel);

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
