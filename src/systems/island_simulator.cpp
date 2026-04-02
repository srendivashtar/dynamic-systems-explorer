#include "island_simulator.h"
#include <imgui.h>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <cstring>

// ── Channel names per layer (index 0 = composite/default view) ─

struct ChannelInfo {
    const char* name;
    float normMin, normMax; // value range for colormap mapping
};

// 5 entries per layer: [0]=composite, [1]=R, [2]=G, [3]=B, [4]=A
static const ChannelInfo LAYER_CHANNELS[][5] = {
    // OceanSurface
    {{"Flow + SST", 0,1}, {"Current U (m/s)", -1, 1}, {"Current V (m/s)", -1, 1},
     {"Wave Height (m)", -5, 5}, {"SST (C)", 15, 35}},
    // OceanMid
    {{"Temperature", 0,1}, {"Current U (m/s)", -0.01, 0.01}, {"Current V (m/s)", -0.01, 0.01},
     {"Temperature (C)", 0, 25}, {"Salinity (PSU)", 30, 36}},
    // OceanDeep
    {{"Sediment + Flow", 0,1}, {"Current U (m/s)", -0.01, 0.01}, {"Current V (m/s)", -0.01, 0.01},
     {"Sediment Load", 0, 0.01}, {"Temperature (C)", 0, 5}},
    // AtmoSurface
    {{"Humidity + Wind", 0,1}, {"Wind U (m/s)", -10, 10}, {"Wind V (m/s)", -10, 10},
     {"Humidity", 0, 1}, {"Pressure (hPa)", 1000, 1025}},
    // AtmoMid
    {{"Cloud Cover", 0,1}, {"Wind U (m/s)", -10, 10}, {"Wind V (m/s)", -10, 10},
     {"Moisture", 0, 1}, {"Cloud Density", 0, 1}},
    // AtmoUpper
    {{"Pressure Systems", 0,1}, {"Wind U (m/s)", -10, 10}, {"Wind V (m/s)", -10, 10},
     {"Pressure (hPa)", 495, 505}, {"Temperature (C)", -25, -15}},
    // Soil
    {{"Moisture", 0,1}, {"Moisture", 0, 1}, {"Nutrients", 0, 0.5},
     {"Erosion Depth", 0, 0.1}, {"Sediment", 0, 0.1}},
    // Flora
    {{"Density", 0,1}, {"Density", 0, 1}, {"Type (0-5)", 0, 5},
     {"Canopy Height", 0, 1}, {"Health", 0, 1}},
    // Fauna
    {{"Population", 0,1}, {"Population", 0, 0.1}, {"Species Mix", 0, 1},
     {"Migration Dir", -1, 1}, {"Stress", 0, 1}},
    // Reef
    {{"Reef Health", 0,1}, {"Coral Cover", 0, 1}, {"Algae Cover", 0, 1},
     {"Invertebrate Density", 0, 1}, {"Reef Health", 0, 1}},
    // Pelagic
    {{"Visitor Density", 0,1}, {"Density", 0, 1}, {"Species Group (0-3)", 0, 3},
     {"Migration Dir", -1, 1}, {"Feeding Activity", 0, 1}},
};

// ── Layer definitions (data-driven) ───────────────────────────

static SimulationLayer makeLayer(LayerId id, const char* name, int interval,
                                  std::vector<LayerId> reads, int colormap) {
    SimulationLayer l;
    l.id = id;
    l.name = name;
    l.tick_interval = interval;
    l.reads = std::move(reads);
    l.default_colormap = colormap;
    l.active = false;
    return l;
}

// ── Constructor / Destructor ──────────────────────────────────

IslandSimulator::IslandSimulator() {
    initLayers();
    rebuildParams();
}

IslandSimulator::~IslandSimulator() {
    freeTextures();
    if (m_terrainTex) glDeleteTextures(1, &m_terrainTex);
    if (m_terrainProgram) glDeleteProgram(m_terrainProgram);
    if (m_compositeProgram) glDeleteProgram(m_compositeProgram);
    if (m_minmaxProgram) glDeleteProgram(m_minmaxProgram);
    if (m_minmaxBuf) glDeleteBuffers(1, &m_minmaxBuf);
    if (m_displayTex) glDeleteTextures(1, &m_displayTex);
    for (auto& l : m_layers) {
        if (l.program) glDeleteProgram(l.program);
    }
}

void IslandSimulator::initLayers() {
    // Colormap indices: 5=Ocean, 3=Viridis, 6=Fire, 13=Green-White-Purple, 2=Inferno, 12=Blue-White-Red, 10=Neon
    m_layers[0]  = makeLayer(LayerId::OceanSurface, "Ocean Surface", 1,
                             {LayerId::AtmoSurface}, 5);
    m_layers[1]  = makeLayer(LayerId::OceanMid, "Ocean Mid", 5,
                             {LayerId::OceanSurface, LayerId::OceanDeep}, 5);
    m_layers[2]  = makeLayer(LayerId::OceanDeep, "Ocean Deep", 10,
                             {LayerId::OceanMid}, 5);
    m_layers[3]  = makeLayer(LayerId::AtmoSurface, "Atmo Surface", 1,
                             {LayerId::OceanSurface}, 3);
    m_layers[4]  = makeLayer(LayerId::AtmoMid, "Atmo Mid", 5,
                             {LayerId::AtmoSurface, LayerId::AtmoUpper, LayerId::OceanSurface}, 3);
    m_layers[5]  = makeLayer(LayerId::AtmoUpper, "Atmo Upper", 20,
                             {LayerId::AtmoMid}, 3);
    m_layers[6]  = makeLayer(LayerId::Soil, "Soil", 10,
                             {LayerId::AtmoSurface}, 6);
    m_layers[7]  = makeLayer(LayerId::Flora, "Flora", 20,
                             {LayerId::Soil, LayerId::AtmoSurface}, 13);
    m_layers[8]  = makeLayer(LayerId::Fauna, "Fauna", 50,
                             {LayerId::Flora, LayerId::Soil}, 2);
    m_layers[9]  = makeLayer(LayerId::Reef, "Reef", 20,
                             {LayerId::OceanSurface, LayerId::OceanMid}, 12);
    m_layers[10] = makeLayer(LayerId::Pelagic, "Pelagic", 100,
                             {LayerId::OceanSurface, LayerId::OceanMid, LayerId::Reef}, 10);
}

// ── Texture management ────────────────────────────────────────

void IslandSimulator::allocateTextures() {
    freeTextures();

    // Terrain texture
    if (!m_terrainTex) {
        glGenTextures(1, &m_terrainTex);
        glBindTexture(GL_TEXTURE_2D, m_terrainTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, m_gridRes, m_gridRes, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    // All layer textures (zero-filled)
    std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);
    for (auto& l : m_layers) {
        for (int i = 0; i < 2; i++) {
            if (!l.tex[i]) {
                glGenTextures(1, &l.tex[i]);
            }
            glBindTexture(GL_TEXTURE_2D, l.tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, m_gridRes, m_gridRes, 0,
                         GL_RGBA, GL_FLOAT, zeros.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    }
}

void IslandSimulator::freeTextures() {
    for (auto& l : m_layers) {
        for (int i = 0; i < 2; i++) {
            if (l.tex[i]) { glDeleteTextures(1, &l.tex[i]); l.tex[i] = 0; }
        }
    }
}

// ── Parameters ────────────────────────────────────────────────

void IslandSimulator::rebuildParams() {
    m_params.clear();
    m_params.push_back({"seed", 0, 99999, 42, (double)m_seed,
        "Random seed for terrain generation. Different seeds produce different islands."});
    m_params.push_back({"island_radius", 0.1, 1.0, 0.4, (double)m_islandRadius,
        "Size of the island relative to the grid. Larger values create bigger islands."});
    m_params.push_back({"peak_count", 1, 5, 2, (double)m_peakCount,
        "Number of volcanic peaks. More peaks create mountain ranges."});
    m_params.push_back({"peak_height", 100, 3000, 800, (double)m_peakHeight,
        "Maximum elevation in meters. Higher peaks create stronger orographic effects."});
    m_params.push_back({"reef_width", 0.0, 0.3, 0.1, (double)m_reefWidth,
        "Width of the shallow reef shelf around the island."});
    m_params.push_back({"bay_depth", 0.0, 0.5, 0.2, (double)m_bayDepth,
        "How deeply bays indent the coastline. Higher values create more irregular coasts."});
    m_params.push_back({"current_dir", 0, 360, 225, (double)m_currentDir,
        "Direction the ocean current comes FROM (degrees). 0=N, 90=E, 180=S, 270=W."});
    m_params.push_back({"current_speed", 0.0, 3.0, 1.5, (double)m_currentSpeed,
        "Background ocean current speed (m/s). Strong currents bring nutrients and create wake patterns."});
    m_params.push_back({"trade_wind", 0.0, 15.0, 7.0, (double)m_tradeWindSpeed,
        "Trade wind speed (m/s). Drives surface currents, evaporation, orographic rain."});
    m_params.push_back({"solar_intensity", 0.0, 3.0, 1.5, (double)m_solarIntensity,
        "Solar heating multiplier. Drives diurnal cycle, land-sea breeze, convective rain."});
    m_params.push_back({"evap_rate", 0.0, 5.0, 2.0, (double)m_evapRate,
        "Evaporation rate multiplier. Higher = more moisture, more rain, faster ecology."});
    m_params.push_back({"ocean_friction", 0.001, 0.1, 0.01, (double)m_oceanFriction,
        "Ocean current friction. Lower = faster currents, more turbulence."});
    m_params.push_back({"atmo_friction", 0.01, 0.2, 0.03, (double)m_atmoFriction,
        "Atmosphere friction. Lower = more dynamic weather patterns."});
    m_params.push_back({"precip_threshold", 0.3, 1.0, 0.5, (double)m_precipThreshold,
        "Humidity threshold for rain. 0.5 = regular tropical rain."});
    m_params.push_back({"preseed_ticks", 1000, 50000, 10000, (double)m_preseedTicks,
        "Number of ticks to pre-simulate after terrain generation. 10000 = ~7 simulated days."});
    m_params.push_back({"ticks_per_frame", 1, 100, 1, (double)m_ticksPerFrame,
        "Simulation speed. Each tick = 60 seconds of simulated time."});
}

void IslandSimulator::setParam(const std::string& name, double value) {
    for (auto& p : m_params) {
        if (p.name == name) { p.value = value; break; }
    }
    if (name == "seed") { m_seed = (int)value; m_terrainDirty = true; }
    else if (name == "island_radius") { m_islandRadius = (float)value; m_terrainDirty = true; }
    else if (name == "peak_count") { m_peakCount = (int)value; m_terrainDirty = true; }
    else if (name == "peak_height") { m_peakHeight = (float)value; m_terrainDirty = true; }
    else if (name == "reef_width") { m_reefWidth = (float)value; m_terrainDirty = true; }
    else if (name == "bay_depth") { m_bayDepth = (float)value; m_terrainDirty = true; }
    else if (name == "ticks_per_frame") { m_ticksPerFrame = (int)value; }
    else if (name == "current_dir") { m_currentDir = (float)value; }
    else if (name == "current_speed") { m_currentSpeed = (float)value; }
    else if (name == "trade_wind") { m_tradeWindSpeed = (float)value; }
    else if (name == "solar_intensity") { m_solarIntensity = (float)value; }
    else if (name == "evap_rate") { m_evapRate = (float)value; }
    else if (name == "ocean_friction") { m_oceanFriction = (float)value; }
    else if (name == "atmo_friction") { m_atmoFriction = (float)value; }
    else if (name == "precip_threshold") { m_precipThreshold = (float)value; }
    else if (name == "preseed_ticks") { m_preseedTicks = (int)value; }
}

void IslandSimulator::reset() {
    m_tick = 0;
    m_playing = false;
    m_terrainDirty = true;
    m_lastError.clear();
    // Re-zero all layer textures
    if (m_layers[0].tex[0]) {
        std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);
        for (auto& l : m_layers) {
            for (int i = 0; i < 2; i++) {
                glBindTexture(GL_TEXTURE_2D, l.tex[i]);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_gridRes, m_gridRes,
                                GL_RGBA, GL_FLOAT, zeros.data());
            }
        }
    }
}

// ── step() — called by App when playing ───────────────────────

void IslandSimulator::step(double) {
    // Not used — simulation runs in dispatchCompute
}

// ── Shader compilation ────────────────────────────────────────

static GLuint compileComputeShader(const std::string& src, std::string& error) {
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    const char* c = src.c_str();
    glShaderSource(shader, 1, &c, nullptr);
    glCompileShader(shader);

    int ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetShaderInfoLog(shader, sizeof(buf), nullptr, buf);
        error = std::string("Compile: ") + buf;
        std::cerr << "[IslandSimulator] GLSL error:\n" << buf << "\n--- Source ---\n" << src << "\n";
        glDeleteShader(shader);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, shader);
    glLinkProgram(prog);
    glDeleteShader(shader);

    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetProgramInfoLog(prog, sizeof(buf), nullptr, buf);
        error = std::string("Link: ") + buf;
        std::cerr << "[IslandSimulator] Link error:\n" << buf << "\n";
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

void IslandSimulator::compileTerrain() {
    if (m_terrainProgram) { glDeleteProgram(m_terrainProgram); m_terrainProgram = 0; }
    std::string src = buildIslandShaderPreamble(m_gridRes) + buildTerrainShaderBody();
    m_terrainProgram = compileComputeShader(src, m_lastError);
}

void IslandSimulator::compileLayer(LayerId id) {
    auto& layer = m_layers[(int)id];
    if (layer.program) { glDeleteProgram(layer.program); layer.program = 0; }

    std::string body;
    switch (id) {
        case LayerId::OceanSurface: body = buildOceanSurfaceShaderBody(); break;
        case LayerId::OceanMid:    body = buildOceanMidShaderBody(); break;
        case LayerId::OceanDeep:   body = buildOceanDeepShaderBody(); break;
        case LayerId::AtmoSurface:  body = buildAtmoSurfaceShaderBody(); break;
        case LayerId::AtmoMid:     body = buildAtmoMidShaderBody(); break;
        case LayerId::AtmoUpper:   body = buildAtmoUpperShaderBody(); break;
        case LayerId::Soil:    body = buildSoilShaderBody(); break;
        case LayerId::Flora:   body = buildFloraShaderBody(); break;
        case LayerId::Fauna:   body = buildFaunaShaderBody(); break;
        case LayerId::Reef:    body = buildReefShaderBody(); break;
        case LayerId::Pelagic: body = buildPelagicShaderBody(); break;
        default: return; // All layers implemented
    }

    std::string src = buildIslandShaderPreamble(m_gridRes) + body;
    layer.program = compileComputeShader(src, m_lastError);
    layer.active = (layer.program != 0);
}

void IslandSimulator::compileComposite() {
    if (m_compositeProgram) { glDeleteProgram(m_compositeProgram); m_compositeProgram = 0; }
    std::string src = buildIslandShaderPreamble(m_gridRes) + buildCompositeShaderBody();
    m_compositeProgram = compileComputeShader(src, m_lastError);
}

void IslandSimulator::compileMinMax() {
    if (m_minmaxProgram) { glDeleteProgram(m_minmaxProgram); m_minmaxProgram = 0; }
    std::string src = buildIslandShaderPreamble(m_gridRes) + buildMinMaxShaderBody();
    m_minmaxProgram = compileComputeShader(src, m_lastError);

    if (!m_minmaxBuf) {
        glGenBuffers(1, &m_minmaxBuf);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_minmaxBuf);
        glBufferData(GL_SHADER_STORAGE_BUFFER, 2 * sizeof(uint32_t), nullptr, GL_DYNAMIC_DRAW);
    }
}

// ── Terrain dispatch ──────────────────────────────────────────

void IslandSimulator::dispatchTerrain() {
    if (!m_terrainProgram) return;
    glUseProgram(m_terrainProgram);
    glBindImageTexture(0, m_terrainTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_grid_res"), m_gridRes);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_seed"), m_seed);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_island_radius"), m_islandRadius);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_peak_count"), m_peakCount);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_peak_height"), m_peakHeight);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_reef_width"), m_reefWidth);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_bay_depth"), m_bayDepth);
    glDispatchCompute((m_gridRes + 15) / 16, (m_gridRes + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
}

// ── Layer dispatch ────────────────────────────────────────────

void IslandSimulator::dispatchLayer(SimulationLayer& layer) {
    if (!layer.active || !layer.program) return;

    glUseProgram(layer.program);
    glBindImageTexture(0, layer.writeTex(), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);

    // Bind terrain at unit 1
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_terrainTex);
    glUniform1i(glGetUniformLocation(layer.program, "u_terrain"), 1);
    glUniform1i(glGetUniformLocation(layer.program, "u_grid_res"), m_gridRes);

    // Bind layer-specific textures
    int texUnit = 2;
    if (layer.id == LayerId::OceanSurface) {
        // Previous ocean state
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_prev"), texUnit++);
        // Atmosphere surface
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::AtmoSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_surface"), texUnit++);
        // Current direction and speed
        float dirRad = m_currentDir * 3.14159265f / 180.0f;
        float cu = -m_currentSpeed * std::sin(dirRad); // convert "from" direction to velocity vector
        float cv = -m_currentSpeed * std::cos(dirRad);
        glUniform2f(glGetUniformLocation(layer.program, "u_bg_current"), cu, cv);
    } else if (layer.id == LayerId::AtmoSurface) {
        // Previous atmo state
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_prev"), texUnit++);
        // Ocean surface
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_surface"), texUnit++);
    } else if (layer.id == LayerId::OceanMid) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_mid_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_surface"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanDeep].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_deep"), texUnit++);
    } else if (layer.id == LayerId::OceanDeep) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_deep_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanMid].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_mid"), texUnit++);
    } else if (layer.id == LayerId::AtmoMid) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_mid_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::AtmoSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_surface"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::AtmoUpper].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_upper"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_surface"), texUnit++);
    } else if (layer.id == LayerId::AtmoUpper) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_upper_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::AtmoMid].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_mid"), texUnit++);
    } else if (layer.id == LayerId::Soil) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_soil_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::AtmoSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_surface"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::Flora].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_flora"), texUnit++);
    } else if (layer.id == LayerId::Flora) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_flora_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::Soil].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_soil"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::AtmoSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_surface"), texUnit++);
        // Fauna for seed dispersal
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::Fauna].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_fauna"), texUnit++);
    } else if (layer.id == LayerId::Fauna) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_fauna_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::Flora].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_flora"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::Soil].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_soil"), texUnit++);
        // Atmosphere for storm stress
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::AtmoSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_atmo_surface"), texUnit++);
    } else if (layer.id == LayerId::Reef) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_reef_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_surface"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanMid].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_mid"), texUnit++);
    } else if (layer.id == LayerId::Pelagic) {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layer.readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_pelagic_prev"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanSurface].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_surface"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::OceanMid].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_ocean_mid"), texUnit++);
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)LayerId::Reef].readTex());
        glUniform1i(glGetUniformLocation(layer.program, "u_reef"), texUnit++);
    }

    glUniform1f(glGetUniformLocation(layer.program, "u_dt"), m_physDt);
    glUniform1i(glGetUniformLocation(layer.program, "u_tick"), m_tick);

    // Forcing parameters (uniforms ignored by shaders that don't declare them)
    glUniform1f(glGetUniformLocation(layer.program, "u_trade_wind_speed"), m_tradeWindSpeed);
    glUniform1f(glGetUniformLocation(layer.program, "u_solar_intensity"), m_solarIntensity);
    glUniform1f(glGetUniformLocation(layer.program, "u_evap_rate"), m_evapRate);
    glUniform1f(glGetUniformLocation(layer.program, "u_ocean_friction"), m_oceanFriction);
    glUniform1f(glGetUniformLocation(layer.program, "u_atmo_friction"), m_atmoFriction);
    glUniform1f(glGetUniformLocation(layer.program, "u_precip_threshold"), m_precipThreshold);

    glDispatchCompute((m_gridRes + 15) / 16, (m_gridRes + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);

    layer.swap();
}

// ── Display compositing ───────────────────────────────────────

void IslandSimulator::compositeDisplay(int w, int h) {
    if (!m_compositeProgram) return;

    // Ensure display texture
    if (m_viewW != w || m_viewH != h || !m_displayTex) {
        if (m_displayTex) glDeleteTextures(1, &m_displayTex);
        glGenTextures(1, &m_displayTex);
        glBindTexture(GL_TEXTURE_2D, m_displayTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_viewW = w; m_viewH = h;
    }

    glUseProgram(m_compositeProgram);
    glBindImageTexture(0, m_displayTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);

    // Terrain
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_terrainTex);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_terrain"), 1);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_grid_res"), m_gridRes);

    // Layer texture
    int modeInt = (int)m_displayMode;
    GLuint layerTex = 0;
    if (modeInt > 0 && modeInt <= NUM_LAYERS) {
        layerTex = m_layers[modeInt - 1].readTex();
    }
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, layerTex ? layerTex : m_terrainTex);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_layer"), 2);

    // Colormap
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_1D, m_colormap.texture());
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_colormap"), 3);

    // Bind all layer textures for the full island composite view (terrain mode)
    auto bindLayer = [&](int unit, const char* name, LayerId id) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, m_layers[(int)id].readTex());
        glUniform1i(glGetUniformLocation(m_compositeProgram, name), unit);
    };
    bindLayer(4, "u_ocean_sfc", LayerId::OceanSurface);
    bindLayer(5, "u_atmo_sfc", LayerId::AtmoSurface);
    bindLayer(6, "u_atmo_mid_layer", LayerId::AtmoMid);
    bindLayer(7, "u_soil_layer", LayerId::Soil);
    bindLayer(8, "u_flora_layer", LayerId::Flora);
    bindLayer(9, "u_fauna_layer", LayerId::Fauna);
    bindLayer(10, "u_reef_layer", LayerId::Reef);
    bindLayer(11, "u_pelagic_layer", LayerId::Pelagic);

    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_display_mode"), modeInt);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_show_coastline"), m_showCoastline ? 1 : 0);
    glUniform2i(glGetUniformLocation(m_compositeProgram, "u_resolution"), w, h);
    glUniform2f(glGetUniformLocation(m_compositeProgram, "u_center"), (float)m_centerX, (float)m_centerY);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_zoom"), (float)m_zoom);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_tick"), m_tick);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_channel"), m_displayChannel);

    // 3D camera uniforms
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_view3d"), m_view3D ? 1 : 0);
    float orbitRad = m_camOrbit * 3.14159265f / 180.0f;
    float tiltRad = m_camTilt * 3.14159265f / 180.0f;
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_cam_orbit"), orbitRad);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_cam_tilt"), tiltRad);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_cam_dist"), m_camDist);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_cam_height"), m_camHeight);

    // Auto-normalization: run minmax reduction on the layer texture
    float normMin = 0.0f, normMax = 1.0f;
    int modeIdx = (int)m_displayMode;
    if (modeIdx > 0 && modeIdx <= NUM_LAYERS && m_minmaxProgram && m_minmaxBuf) {
        GLuint layerTexForMinMax = m_layers[modeIdx - 1].readTex();

        // Reset SSBO to extreme values
        // min = MAX_UINT (will be atomicMin'd down), max = 0 (will be atomicMax'd up)
        uint32_t resetData[2] = {0xFFFFFFFFu, 0x00000000u};
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_minmaxBuf);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 2 * sizeof(uint32_t), resetData);

        // Dispatch minmax reduction
        glUseProgram(m_minmaxProgram);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_minmaxBuf);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, m_terrainTex);
        glUniform1i(glGetUniformLocation(m_minmaxProgram, "u_terrain"), 1);
        glUniform1i(glGetUniformLocation(m_minmaxProgram, "u_grid_res"), m_gridRes);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, layerTexForMinMax);
        glUniform1i(glGetUniformLocation(m_minmaxProgram, "u_layer"), 2);
        glUniform1i(glGetUniformLocation(m_minmaxProgram, "u_channel"), m_displayChannel);
        glUniform1i(glGetUniformLocation(m_minmaxProgram, "u_display_mode"), modeIdx);
        glDispatchCompute((m_gridRes + 15) / 16, (m_gridRes + 15) / 16, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

        // Read back min/max
        uint32_t result[2];
        glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 2 * sizeof(uint32_t), result);

        // Convert ordered uint back to float
        auto orderedToFloat = [](uint32_t u) -> float {
            uint32_t mask = ((u >> 31) - 1u) | 0x80000000u;
            u ^= mask;
            float f;
            memcpy(&f, &u, sizeof(float));
            return f;
        };

        normMin = orderedToFloat(result[0]);
        normMax = orderedToFloat(result[1]);

        // Add small margin so edges aren't clipped
        float range = normMax - normMin;
        if (range < 1e-6f) { normMin -= 0.5f; normMax += 0.5f; }
        else { normMin -= range * 0.02f; normMax += range * 0.02f; }

        // Re-bind composite program
        glUseProgram(m_compositeProgram);
    }

    glUniform2f(glGetUniformLocation(m_compositeProgram, "u_norm_range"), normMin, normMax);

    glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    glActiveTexture(GL_TEXTURE0);
}

// ── Main dispatch (called every frame) ────────────────────────

void IslandSimulator::dispatchCompute(int w, int h) {
    if (!m_colormapReady) {
        m_colormap.init();
        m_colormapReady = true;
    }

    // First-time setup
    if (!m_terrainTex) {
        allocateTextures();
        compileTerrain();
        compileLayer(LayerId::OceanSurface);
        compileLayer(LayerId::OceanMid);
        compileLayer(LayerId::OceanDeep);
        compileLayer(LayerId::AtmoSurface);
        compileLayer(LayerId::AtmoMid);
        compileLayer(LayerId::AtmoUpper);
        compileLayer(LayerId::Soil);
        compileLayer(LayerId::Flora);
        compileLayer(LayerId::Fauna);
        compileLayer(LayerId::Reef);
        compileLayer(LayerId::Pelagic);
        compileComposite();
        compileMinMax();
    }

    // Regenerate terrain if dirty
    if (m_terrainDirty && m_terrainProgram) {
        dispatchTerrain();
        m_terrainDirty = false;
        m_tick = 0;
        // Re-zero layers
        std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);
        for (auto& l : m_layers) {
            for (int i = 0; i < 2; i++) {
                glBindTexture(GL_TEXTURE_2D, l.tex[i]);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_gridRes, m_gridRes,
                                GL_RGBA, GL_FLOAT, zeros.data());
            }
        }
        // Start pre-seeding
        m_preseeding = true;
        m_preseedProgress = 0;
    }

    // Pre-seeding: run many ticks without visualization, batched per frame
    if (m_preseeding) {
        // Run 500 ticks per frame during preseed (fast, no compositing overhead)
        int batchSize = 500;
        int remaining = m_preseedTicks - m_preseedProgress;
        int toRun = std::min(batchSize, remaining);
        for (int t = 0; t < toRun; t++) {
            for (auto& layer : m_layers) {
                if (layer.active && (m_tick % layer.tick_interval == 0)) {
                    dispatchLayer(layer);
                }
            }
            m_tick++;
        }
        m_preseedProgress += toRun;
        if (m_preseedProgress >= m_preseedTicks) {
            m_preseeding = false;
            m_playing = false;
            // Snap to morning (6am) so the user sees the island in daylight
            // Diurnal cycle: 1440 ticks = 24 hours. 6am = tick 360 into a day.
            int tickInDay = m_tick % 1440;
            int morningTick = 360;
            if (tickInDay > morningTick + 100) {
                m_tick += (1440 - tickInDay + morningTick); // advance to next morning
            } else if (tickInDay < morningTick - 100) {
                m_tick += (morningTick - tickInDay); // advance to this morning
            }
        }
        // Still composite so user sees progress
        compositeDisplay(w, h);
        return;
    }

    // Advance simulation
    if (m_playing) {
        for (int t = 0; t < m_ticksPerFrame; t++) {
            // Update order: atmo first (so ocean reads fresh wind), then ocean
            // Phase 1: only OceanSurface and AtmoSurface are active
            for (auto& layer : m_layers) {
                if (layer.active && (m_tick % layer.tick_interval == 0)) {
                    dispatchLayer(layer);
                }
            }
            m_tick++;
        }
    }

    // Always composite the display
    compositeDisplay(w, h);
}

// ── Public tick for testing ───────────────────────────────────

void IslandSimulator::advanceTick() {
    for (auto& layer : m_layers) {
        if (layer.active && (m_tick % layer.tick_interval == 0)) {
            dispatchLayer(layer);
        }
    }
    m_tick++;
}

// ── Interaction ───────────────────────────────────────────────

void IslandSimulator::onScroll(double, double yoff, bool ctrl, bool shift, bool alt) {
    if (m_view3D) {
        if (ctrl) {
            // Ctrl+scroll: terrain height exaggeration
            m_camHeight *= (yoff > 0) ? 1.1f : 0.9f;
            m_camHeight = std::max(0.1f, std::min(5.0f, m_camHeight));
        } else {
            // Scroll: zoom (camera distance)
            m_camDist *= (yoff > 0) ? 0.9f : 1.1f;
            m_camDist = std::max(0.05f, std::min(10.0f, m_camDist));
        }
    } else {
        m_zoom *= (yoff > 0) ? 1.1 : 0.9;
        m_zoom = std::max(0.5, std::min(50.0, m_zoom));
    }
}

void IslandSimulator::onDrag(double dx, double dy) {
    if (m_view3D) {
        // Drag: orbit camera
        m_camOrbit += (float)dx * 0.3f;
        m_camTilt += (float)dy * 0.3f;
        m_camTilt = std::max(5.0f, std::min(89.0f, m_camTilt));
    } else {
        double scale = 1.0 / (m_zoom * m_viewW);
        m_centerX -= dx * scale;
        m_centerY += dy * scale;
    }
}

void IslandSimulator::onKeyPress(int key) {
    if (!m_view3D) return;

    float speed = 0.05f * m_camDist; // pan speed scales with zoom
    float orbitRad = m_camOrbit * 3.14159265f / 180.0f;
    // Forward/right in world XZ plane based on orbit angle
    float fwdX = -std::sin(orbitRad);
    float fwdZ = -std::cos(orbitRad);
    float rightX = std::cos(orbitRad);
    float rightZ = -std::sin(orbitRad);

    if (key == 0x57) { m_centerX += fwdX * speed; m_centerY += fwdZ * speed; } // W
    if (key == 0x53) { m_centerX -= fwdX * speed; m_centerY -= fwdZ * speed; } // S
    if (key == 0x41) { m_centerX -= rightX * speed; m_centerY -= rightZ * speed; } // A
    if (key == 0x44) { m_centerX += rightX * speed; m_centerY += rightZ * speed; } // D
}

// ── Custom UI ─────────────────────────────────────────────────

void IslandSimulator::drawCustomUI() {
    // Mode selector
    int mode = (int)m_displayMode;
    if (ImGui::BeginCombo("View Layer", DISPLAY_MODE_NAMES[mode])) {
        for (int i = 0; i < (int)DisplayMode::COUNT; i++) {
            // Phase 1: only terrain, ocean surface, atmo surface are meaningful
            if (ImGui::Selectable(DISPLAY_MODE_NAMES[i], i == mode)) {
                m_displayMode = (DisplayMode)i;
                m_displayChannel = 0; // reset to composite view
                if (i > 0 && i <= NUM_LAYERS) {
                    m_colormap.select(m_layers[i - 1].default_colormap);
                }
            }
        }
        ImGui::EndCombo();
    }

    // Channel selector (only for dynamic layers, not terrain)
    if (mode > 0 && mode <= NUM_LAYERS) {
        int layerIdx = mode - 1;
        const char* currentChannel = LAYER_CHANNELS[layerIdx][m_displayChannel].name;
        if (ImGui::BeginCombo("Channel", currentChannel)) {
            for (int c = 0; c < 5; c++) {
                bool selected = (c == m_displayChannel);
                if (ImGui::Selectable(LAYER_CHANNELS[layerIdx][c].name, selected)) {
                    m_displayChannel = c;
                }
            }
            ImGui::EndCombo();
        }
    }

    // Simulation controls
    if (ImGui::CollapsingHeader("Simulation", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Pre-seed progress
        if (m_preseeding) {
            float pct = (float)m_preseedProgress / (float)m_preseedTicks;
            char buf[64];
            snprintf(buf, sizeof(buf), "Pre-seeding: %d/%d (%.0f%%)", m_preseedProgress, m_preseedTicks, pct * 100);
            ImGui::ProgressBar(pct, ImVec2(-1, 0), buf);
            float simDays = m_tick * m_physDt / 86400.0f;
            ImGui::Text("Simulated: %.1f days", simDays);
        } else {
            if (ImGui::Button(m_playing ? "Pause" : "Play")) {
                m_playing = !m_playing;
            }
            ImGui::SameLine();
            if (ImGui::Button("Step")) {
                for (auto& layer : m_layers) {
                    if (layer.active && (m_tick % layer.tick_interval == 0)) {
                        dispatchLayer(layer);
                    }
                }
                m_tick++;
            }
            ImGui::SameLine();
            if (ImGui::Button("Pre-seed")) {
                m_preseeding = true;
                m_preseedProgress = 0;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Run %d ticks without display to develop ecosystems.\nTakes a few seconds.", m_preseedTicks);
            }

            float simDays = m_tick * m_physDt / 86400.0f;
            ImGui::Text("Tick: %d (%.1f days simulated)", m_tick, simDays);
        }

        // Colormap
        if (ImGui::BeginCombo("Colormap", m_colormap.name(m_colormap.selected()))) {
            for (int i = 0; i < m_colormap.count(); i++) {
                if (ImGui::Selectable(m_colormap.name(i), i == m_colormap.selected())) {
                    m_colormap.select(i);
                }
            }
            ImGui::EndCombo();
        }

        ImGui::Checkbox("Show coastline", &m_showCoastline);
        ImGui::Checkbox("3D View", &m_view3D);
        if (m_view3D) {
            ImGui::SliderFloat("Height scale", &m_camHeight, 0.1f, 5.0f, "%.1f");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Vertical exaggeration. Ctrl+scroll to adjust.");
        }
    }

    // Terrain controls
    if (ImGui::CollapsingHeader("Terrain")) {
        if (ImGui::Button("Regenerate")) {
            m_terrainDirty = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Rebuild terrain and reset all simulation layers");
        }
    }

    // Error display
    if (!m_lastError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
        ImGui::TextWrapped("Error: %s", m_lastError.c_str());
        ImGui::PopStyleColor();
    }
}
