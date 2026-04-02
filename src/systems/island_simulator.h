#pragma once
#include "system.h"
#include "../render/colormap.h"
#include <glad/gl.h>
#include <imgui.h>
#include <string>
#include <vector>
#include <array>

// ── Layer IDs ──────────────────────────────────────────────────

enum class LayerId : int {
    OceanSurface = 0,
    OceanMid,
    OceanDeep,
    AtmoSurface,
    AtmoMid,
    AtmoUpper,
    Soil,
    Flora,
    Fauna,
    Reef,
    Pelagic,
    COUNT
};

static constexpr int NUM_LAYERS = (int)LayerId::COUNT;

// ── Display mode (terrain + layers) ───────────────────────────

enum class DisplayMode : int {
    Terrain = 0,
    OceanSurface,
    OceanMid,
    OceanDeep,
    AtmoSurface,
    AtmoMid,
    AtmoUpper,
    Soil,
    Flora,
    Fauna,
    Reef,
    Pelagic,
    COUNT
};

static const char* DISPLAY_MODE_NAMES[] = {
    "Terrain",
    "Ocean Surface", "Ocean Mid", "Ocean Deep",
    "Atmo Surface", "Atmo Mid", "Atmo Upper",
    "Soil", "Flora", "Fauna",
    "Reef Ecosystem", "Pelagic Life"
};

// ── Simulation Layer ──────────────────────────────────────────

struct SimulationLayer {
    LayerId id;
    const char* name;
    int tick_interval;
    std::vector<LayerId> reads;
    GLuint program = 0;
    GLuint tex[2] = {0, 0};
    int current = 0;
    int default_colormap;
    bool active = false;  // false until shader is compiled

    GLuint readTex()  const { return tex[current]; }
    GLuint writeTex() const { return tex[1 - current]; }
    void swap() { current = 1 - current; }
};

// ── Island Simulator ──────────────────────────────────────────

class IslandSimulator : public DynamicSystem {
public:
    IslandSimulator();
    ~IslandSimulator();

    const char* name() const override { return "Island Simulator"; }
    std::vector<ParamDescriptor>& params() override { return m_params; }
    void setParam(const std::string& name, double value) override;
    void step(double dt) override;
    void reset() override;

    bool usesGpu() const override { return true; }
    unsigned int getTexture() const override { return m_displayTex; }
    void dispatchCompute(int w, int h) override;

    void onScroll(double xoff, double yoff, bool ctrl, bool shift, bool alt) override;
    void onDrag(double dx, double dy) override;
    void onKeyPress(int key) override;

    void drawCustomUI();

    // Public simulation control for testing
    void advanceTick();       // run one simulation tick
    int currentTick() const { return m_tick; }
    bool isPlaying() const { return m_playing; }
    void setPlaying(bool p) { m_playing = p; }

    // Layer access for diagnostics
    GLuint terrainTexture() const { return m_terrainTex; }
    const std::array<SimulationLayer, NUM_LAYERS>& layers() const { return m_layers; }
    int gridRes() const { return m_gridRes; }
    void setCameraOrbit(float deg) { m_camOrbit = deg; }
    void setCameraTilt(float deg) { m_camTilt = deg; }
    void setCameraDist(float d) { m_camDist = d; }

private:
    // Terrain
    GLuint m_terrainTex = 0;
    int m_gridRes = 512;
    GLuint m_terrainProgram = 0;
    bool m_terrainDirty = true;

    // Terrain parameters
    int m_seed = 42;
    float m_islandRadius = 0.4f;
    int m_peakCount = 2;
    float m_peakHeight = 800.0f;
    float m_reefWidth = 0.1f;
    float m_bayDepth = 0.2f;
    float m_currentDir = 225.0f;
    float m_currentSpeed = 1.5f;    // strong default current
    float m_tradeWindSpeed = 7.0f;  // stronger default wind
    float m_solarIntensity = 1.5f;  // visible diurnal cycle
    float m_evapRate = 2.0f;        // enough evaporation for rain
    float m_oceanFriction = 0.01f;  // lower friction = more dynamic
    float m_atmoFriction = 0.03f;
    float m_precipThreshold = 0.5f; // low enough for regular rain

    // Pre-seeding
    int m_preseedTicks = 10000;
    int m_preseedProgress = 0;
    bool m_preseeding = false;

    // Layers
    std::array<SimulationLayer, NUM_LAYERS> m_layers;
    void initLayers();
    void allocateTextures();
    void freeTextures();

    // Simulation state
    int m_tick = 0;
    bool m_playing = false;
    int m_ticksPerFrame = 1;
    float m_physDt = 60.0f; // seconds per tick

    // Display
    DisplayMode m_displayMode = DisplayMode::Terrain;
    int m_displayChannel = 0; // which channel to visualize (0-4, 0=default/composite)
    GLuint m_displayTex = 0;
    ColormapManager m_colormap;
    bool m_colormapReady = false;
    bool m_showContours = false;
    bool m_showCoastline = true;
    double m_centerX = 0.5, m_centerY = 0.5;
    double m_zoom = 1.0;
    int m_viewW = 0, m_viewH = 0;

    // 3D camera (orbit around island)
    bool m_view3D = true;
    float m_camOrbit = 45.0f;     // horizontal angle (degrees)
    float m_camTilt = 50.0f;      // moderate angle — shows both terrain relief and land area
    float m_camDist = 0.7f;       // balanced: close enough to see detail, far enough for full island
    float m_camHeight = 0.15f;    // reduced vertical exaggeration for realistic proportions

    // Params (sliders)
    std::vector<ParamDescriptor> m_params;
    void rebuildParams();

    // Shader management
    void compileTerrain();
    void compileLayer(LayerId id);
    void dispatchTerrain();
    void dispatchLayer(SimulationLayer& layer);
    std::string m_lastError;

    // Display compositing
    GLuint m_compositeProgram = 0;
    GLuint m_minmaxProgram = 0;   // reduction shader for auto-normalization
    GLuint m_minmaxBuf = 0;       // SSBO holding float[2] = {min, max}
    void compileComposite();
    void compileMinMax();
    void compositeDisplay(int w, int h);
};

// ── Shader source builders (implemented in island_layer_shaders.cpp) ──

std::string buildIslandShaderPreamble(int gridRes);
std::string buildTerrainShaderBody();
std::string buildOceanSurfaceShaderBody();
std::string buildAtmoSurfaceShaderBody();
std::string buildCompositeShaderBody();
std::string buildMinMaxShaderBody();
std::string buildOceanMidShaderBody();
std::string buildOceanDeepShaderBody();
std::string buildAtmoMidShaderBody();
std::string buildAtmoUpperShaderBody();
std::string buildSoilShaderBody();
std::string buildFloraShaderBody();
std::string buildFaunaShaderBody();
std::string buildReefShaderBody();
std::string buildPelagicShaderBody();
