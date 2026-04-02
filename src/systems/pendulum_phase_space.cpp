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

static std::vector<PhaseVarState> makeVars() {
    const double PI = 3.14159265358979323846;
    return {
        {"theta1", "theta1", 2.0,    -PI, PI, "Initial angle of the upper arm (radians). 0=down, pi=up. Used as X axis by default."},
        {"theta2", "theta2", 2.5,    -PI, PI, "Initial angle of the lower arm (radians). Used as Y axis by default."},
        {"omega1", "omega1", 0.0,    -10.0, 10.0, "Initial angular velocity of the upper arm (rad/s). Non-zero values add kinetic energy."},
        {"omega2", "omega2", 0.0,    -10.0, 10.0, "Initial angular velocity of the lower arm (rad/s). Try varying this as an axis."},
        {"L1",     "L1",     1.0,    0.1, 3.0, "Length of the upper arm. Affects swing period and coupling strength."},
        {"L2",     "L2",     1.0,    0.1, 3.0, "Length of the lower arm. Asymmetric lengths change the chaos boundary."},
        {"m1",     "m1",     1.0,    0.1, 10.0, "Mass of the upper bob. Heavier upper mass reduces energy transfer to the lower arm."},
        {"m2",     "m2",     1.0,    0.1, 10.0, "Mass of the lower bob. Heavier lower mass increases sensitivity to initial conditions."},
        {"gravity", "g",     9.81,   0.1, 20.0, "Gravitational acceleration. Lower values make the system swing more slowly."},
    };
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

// == Live simulation (CPU RK4) ==============================================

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

// == Shader generation ======================================================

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
    s << "uniform vec2 u_axis_min;\n"; // physical min of each axis (for tiling wrap)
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

    // Wrap into physical axis range for seamless tiling
    ax = u_axis_min.x + mod(ax - u_axis_min.x, u_range.x);
    ay = u_axis_min.y + mod(ay - u_axis_min.y, u_range.y);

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

// == Shader compile & dispatch ==============================================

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

    glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    glActiveTexture(GL_TEXTURE0);
    m_dirty = false;
}

// == Custom UI ==============================================================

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

    // == Bottom half: Phase trajectory ==================================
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
