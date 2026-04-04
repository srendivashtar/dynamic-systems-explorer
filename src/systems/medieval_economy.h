#pragma once
#include "system.h"
#include "../render/colormap.h"
#include <glad/gl.h>
#include <imgui.h>
#include <string>
#include <vector>
#include <array>

// ── Commodities ──────────────────────────────────────────────

static constexpr int NUM_COMMODITIES = 12;

enum class Commodity : int {
    Wheat = 0,
    Barley,
    Wool,
    Meat,
    Timber,
    Iron,
    Cloth,
    Tools,
    Stone,
    Fish,
    Ale,
    Luxury
};

// ── Settlement ───────────────────────────────────────────────

struct Settlement {
    glm::vec2 pos;                  // position on grid (UV coordinates)
    int type;                       // 0=village, 1=market, 2=city, 3=port, 4=mine
    int population;                 // households (1 household ~ 5 people)
    float goods[NUM_COMMODITIES];   // stored quantities of each commodity
    float prices[NUM_COMMODITIES];  // local market price per unit
    float money;                    // coins in circulation
    float skills[4];                // farming, crafting, trading, military (0-1)
    float culture;                  // literacy + religious influence (0-1)
    float health;                   // disease resistance (0-1)
    int lord;                       // controlling manor index (-1 = free town)
    float taxRate;                  // fraction of production taken by lord
    float buildings[5];             // church, mill, smithy, market_hall, walls (0-1 each)
    std::vector<int> connections;   // indices of connected settlements
    std::vector<float> roadQuality; // quality of each connection (0-1)
    bool isRiverPort;               // on navigable river
    bool isCoastalPort;             // on coast

    // Phase 4: Disease tracking
    bool diseaseActive = false;     // currently suffering from plague
    int diseaseTicks = 0;           // ticks remaining in current plague
    int immunityTicks = 0;          // ticks of immunity after plague
};

// ── GPU grid layers ──────────────────────────────────────────

enum class MedEconLayer : int {
    Terrain = 0,
    Weather,
    Agriculture,
    LandUse,
    COUNT
};

static constexpr int NUM_MED_LAYERS = (int)MedEconLayer::COUNT;

// ── Display modes ────────────────────────────────────────────

enum class MedDisplayMode : int {
    TerrainView = 0,
    FoodView,
    LandUseView,
    PopulationView,
    WeatherView,
    TradeFlowView,
    WealthView,
    FeudalView,
    COUNT
};

static const char* MED_DISPLAY_MODE_NAMES[] = {
    "Terrain",
    "Food Production",
    "Land Use",
    "Population",
    "Weather",
    "Trade Flow",
    "Wealth",
    "Feudal Territories"
};

// ── Medieval Economy Simulator ───────────────────────────────

class MedievalEconomy : public DynamicSystem {
public:
    MedievalEconomy();
    ~MedievalEconomy();

    const char* name() const override { return "Medieval Economy"; }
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

    // Public simulation control
    void advanceTick();
    int currentTick() const { return m_tick; }
    int dayOfYear() const { return m_dayOfYear; }
    int year() const { return m_year; }
    bool isPlaying() const { return m_playing; }
    void setPlaying(bool p) { m_playing = p; }

    // Settlement access for diagnostics
    const std::vector<Settlement>& settlements() const { return m_settlements; }
    GLuint terrainTexture() const { return m_terrainTex; }
    int gridRes() const { return m_gridRes; }

    void setCameraOrbit(float deg) { m_camOrbit = deg; }
    void setCameraTilt(float deg) { m_camTilt = deg; }
    void setCameraDist(float d) { m_camDist = d; }

private:
    // ── GPU state: terrain ──
    GLuint m_terrainTex = 0;
    int m_gridRes = 512;
    GLuint m_terrainProgram = 0;
    bool m_terrainDirty = true;

    // ── GPU state: layer textures (ping-pong) ──
    GLuint m_layerTex[NUM_MED_LAYERS][2] = {};  // [layer][ping/pong]
    int m_layerCurrent[NUM_MED_LAYERS] = {};     // which index is current read
    GLuint m_layerProgram[NUM_MED_LAYERS] = {};  // compute programs per layer

    GLuint layerReadTex(MedEconLayer l) const {
        int i = (int)l;
        return m_layerTex[i][m_layerCurrent[i]];
    }
    GLuint layerWriteTex(MedEconLayer l) const {
        int i = (int)l;
        return m_layerTex[i][1 - m_layerCurrent[i]];
    }
    void layerSwap(MedEconLayer l) {
        int i = (int)l;
        m_layerCurrent[i] = 1 - m_layerCurrent[i];
    }

    // ── GPU state: display compositing ──
    GLuint m_displayTex = 0;
    GLuint m_compositeProgram = 0;
    GLuint m_settlementSSBO = 0;
    GLuint m_roadSSBO = 0;
    GLuint m_tradeSSBO = 0;
    GLuint m_tradeInfoSSBO = 0;
    GLuint m_wealthSSBO = 0;
    GLuint m_feudalSSBO = 0;

    // ── Terrain parameters ──
    int m_seed = 1066;
    float m_highlandFrac = 0.3f;
    int m_riverCount = 8;
    float m_coastRough = 0.5f;
    float m_fertilityGrad = 0.7f;
    float m_forestInit = 0.5f;
    float m_oreDensity = 0.1f;

    // ── CPU state: settlement network ──
    std::vector<Settlement> m_settlements;
    void placeSettlements();
    void generateRoads();

    // ── CPU state: economic simulation ──
    void economicTick();
    void marketPriceDiscovery();
    void villageToMarketTrade();
    void interMarketTrade();
    void coastalRiverTrade();
    void fullConsumption();
    void populationModel();

    // ── Phase 3: Crafting, Buildings, Feudal ──
    void craftGoods();
    void buildInfrastructure();
    void lordSpending();
    void checkUpgrades();

    // ── Phase 4: Social dynamics, disease, events ──
    void socialPhase();
    void diseasePhase();
    void checkEvents();

    // Phase 4: Event state
    int m_badHarvestQuadrant = -1;  // which quadrant has bad harvest (-1 = none)
    int m_badHarvestTicks = 0;      // ticks remaining for bad harvest
    int m_lastBadHarvestTick = 0;   // tick of last bad harvest

    // ── Phase 3: Feudal tracking ──
    // Track how many ticks each village has met upgrade conditions
    std::vector<int> m_upgradeProgress; // per-settlement counter for village->market upgrade

    // ── Trade flow tracking (for visualization) ──
    // Per road segment: net trade volume this tick (source→dest direction positive)
    // Indexed by settlement pair (same ordering as road upload)
    struct TradeFlow {
        int srcIdx, dstIdx;
        float volume;       // total goods volume moved this tick
        float direction;    // +1 = src→dst, -1 = dst→src
    };
    std::vector<TradeFlow> m_tradeFlows;

    // ── Simulation clock ──
    int m_tick = 0;
    int m_dayOfYear = 0;  // 0-364
    int m_year = 0;
    bool m_playing = false;
    int m_ticksPerFrame = 1;

    // ── Pre-seeding ──
    int m_preseedYears = 50;
    int m_preseedTicks = 0;   // computed as preseedYears * 365
    int m_preseedProgress = 0;
    bool m_preseeding = false;

    // ── Display ──
    MedDisplayMode m_displayMode = MedDisplayMode::TerrainView;
    ColormapManager m_colormap;
    bool m_colormapReady = false;

    // ── 3D camera (orbit around terrain) ──
    bool m_view3D = true;
    float m_camOrbit = 45.0f;    // horizontal angle (degrees)
    float m_camTilt = 50.0f;     // vertical angle (degrees)
    float m_camDist = 0.7f;      // distance from center
    float m_camHeight = 0.15f;   // vertical offset

    // ── Viewport ──
    int m_viewW = 0, m_viewH = 0;

    // ── Parameters (sliders) ──
    std::vector<ParamDescriptor> m_params;
    void rebuildParams();

    // ── Shader management ──
    void compileTerrain();
    void compileLayer(MedEconLayer id);
    void compileComposite();
    void dispatchTerrain();
    void dispatchLayer(MedEconLayer id);
    void compositeDisplay(int w, int h);
    std::string m_lastError;

    // ── Texture management ──
    void allocateTextures();
    void freeTextures();
};

// ── Shader source builders (implemented in medieval_shaders.cpp) ──

std::string buildMedShaderPreamble(int gridRes);
std::string buildMedTerrainShaderBody();
std::string buildMedRiverShaderBody();
std::string buildMedWeatherShaderBody();
std::string buildMedAgricultureShaderBody();
std::string buildMedLandUseShaderBody();
std::string buildMedCompositeShaderBody();
