#pragma once
#include "system.h"
#include "../render/colormap.h"
#include <glad/gl.h>
#include <imgui.h>
#include <string>
#include <vector>
#include <array>

// ── Constants ────────────────────────────────────────────────

static constexpr int MAX_BEES     = 50000;
static constexpr int HIVE_SIZE    = 256;
static constexpr int MAX_FLOWERS  = 20;

// ── Bee Roles ────────────────────────────────────────────────

enum class BeeRole : int {
    Forager = 0,
    Nurse,
    Builder,
    Guard,
    Heater,
    Scout,
    Queen,
    Drone,
    Larva
};

// ── Display Modes ────────────────────────────────────────────

enum class BeeDisplayMode : int {
    HiveOverview = 0,
    ForagerMap,
    TemperatureMap,
    ResourceMap,
    ColonyStats,
    COUNT
};

static const char* BEE_DISPLAY_MODE_NAMES[] = {
    "Hive Overview",
    "Forager Map",
    "Temperature Map",
    "Resource Map",
    "Colony Stats"
};

// ── Flower Patch ─────────────────────────────────────────────

struct FlowerPatch {
    glm::vec2 pos;      // world position (outside hive, distance 50-500 from center)
    float nectar;        // remaining nectar (0-1, regrows at 0.001/tick)
    float pollen;        // remaining pollen (0-1)
    float quality;       // nectar richness (0-1)
    int known;           // discovered by scout (1=yes, 0=no)
};

// ── Colony Statistics ────────────────────────────────────────

struct ColonyStats {
    int totalPopulation;
    int foragerCount;
    int nurseCount;
    int builderCount;
    int guardCount;
    int heaterCount;
    int scoutCount;
    int droneCount;
    int broodCount;
    float honeyReserves;     // total honey stored (0-1 per cell, summed)
    float pollenReserves;    // total pollen stored
    float avgTemperature;    // average brood area temperature
    float queenLayingRate;   // eggs per 100 ticks
    float foragerReturnRate; // successful returns per 100 ticks
    int combCells;           // number of built comb cells
    float honeyCapacity;     // max possible honey (honey cell count)
};

// ── Active Events ───────────────────────────────────────────

enum class ColonyEvent : int {
    None = 0,
    WaspAttack,
    BearAttack,
    Swarming,
    VarroaMite,
    Robbing,
    Rain,
    COUNT
};

static const char* COLONY_EVENT_NAMES[] = {
    "None", "Wasp Attack", "Bear Attack", "Swarming",
    "Varroa Mite", "Robbing", "Rain"
};

// ── Bee Colony Simulator ─────────────────────────────────────

class BeeColony : public DynamicSystem {
public:
    BeeColony();
    ~BeeColony();

    const char* name() const override { return "Bee Colony"; }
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
    void drawStatsPanel(); // right-hand panel with graphs

    // Public simulation control
    void advanceTick();
    int currentTick() const { return m_tick; }
    int season() const { return m_tick / 1000; }  // 0=spring, 1=summer, 2=autumn, 3=winter
    bool isPlaying() const { return m_playing; }
    void setPlaying(bool p) { m_playing = p; }

    // Colony access for diagnostics
    const ColonyStats& colonyStats() const { return m_stats; }
    const std::vector<FlowerPatch>& flowers() const { return m_flowers; }

private:
    // ── GPU state: hive grid (256x256 RGBA32F) ──
    // R=cell type, G=fill level, B=temperature, A=age
    GLuint m_hiveTex[2] = {0, 0};  // ping-pong
    int m_hiveCurrent = 0;

    GLuint hiveReadTex()  const { return m_hiveTex[m_hiveCurrent]; }
    GLuint hiveWriteTex() const { return m_hiveTex[1 - m_hiveCurrent]; }
    void hiveSwap() { m_hiveCurrent = 1 - m_hiveCurrent; }

    // ── GPU state: bee particle SSBO ──
    // 48 bytes per bee (3 vec4s): pos, vel, role, state, energy, carried, target, age, flags
    GLuint m_beeSSBO = 0;

    // ── GPU state: flower uniform buffer ──
    GLuint m_flowerUBO = 0;

    // ── GPU programs ──
    GLuint m_hiveUpdateProgram = 0;     // compute: update hive grid cells
    GLuint m_beeBehaviourProgram = 0;   // compute: update bee particles
    GLuint m_compositeProgram = 0;      // compute: render visualization

    // ── Display ──
    GLuint m_displayTex = 0;
    BeeDisplayMode m_displayMode = BeeDisplayMode::HiveOverview;
    ColormapManager m_colormap;
    bool m_colormapReady = false;

    // ── CPU state: flower patches ──
    std::vector<FlowerPatch> m_flowers;

    // ── CPU state: colony statistics ──
    ColonyStats m_stats = {};

    // History for graphs (circular buffer, max 500 points)
    static constexpr int STATS_HISTORY_SIZE = 500;
    int m_historyIdx = 0;
    int m_historyCount = 0;
    float m_histPopulation[STATS_HISTORY_SIZE] = {};
    float m_histHoney[STATS_HISTORY_SIZE] = {};
    float m_histBrood[STATS_HISTORY_SIZE] = {};
    float m_histTemperature[STATS_HISTORY_SIZE] = {};
    float m_histForagers[STATS_HISTORY_SIZE] = {};
    float m_histNurses[STATS_HISTORY_SIZE] = {};
    float m_histGuards[STATS_HISTORY_SIZE] = {};

    // ── Player parameters ──
    float m_foragerPct      = 40.0f;    // % of new adults become foragers
    float m_nursePct        = 25.0f;    // % become nurses
    float m_builderPct      = 10.0f;    // % become builders
    float m_guardPct        = 10.0f;    // % become guards
    float m_heaterPct       = 10.0f;    // % become heaters
    float m_scoutPct        =  5.0f;    // % become scouts
    float m_targetTemp      = 35.0f;    // target brood temperature (C)
    float m_foragerRange    = 200.0f;   // max foraging distance
    float m_guardAggression =  0.5f;    // how quickly guards engage threats (0-1)
    float m_droneProduction =  0.0f;    // 0=off, 1=on
    int   m_ticksPerFrame   =  5;       // simulation speed (1-50)

    // ── Simulation clock ──
    int  m_tick    = 0;
    int  m_season  = 0;       // 0=spring, 1=summer, 2=autumn, 3=winter
    bool m_playing = false;

    // ── Seasonal / Weather state ──
    float m_outsideTemp     = 20.0f;   // current outside temperature
    float m_seasonFactor    = 1.0f;    // flower nectar multiplier (0-1)
    bool  m_isRaining       = false;   // rain prevents foraging
    int   m_rainTicksLeft   = 0;       // countdown for current rain

    // ── Predator / Event state ──
    ColonyEvent m_activeEvent   = ColonyEvent::None;
    int         m_eventTicksLeft = 0;   // countdown for active event
    int         m_lastWaspTick   = 0;
    int         m_lastBearTick   = 0;
    int         m_lastVarroaTick = 0;
    bool        m_varroaActive   = false;
    int         m_varroaTicksLeft = 0;

    // ── Pre-seeding ──
    int  m_preseedTicks    = 2000;
    int  m_preseedProgress = 0;
    bool m_preseeding      = false;

    // ── Viewport ──
    int m_viewW = 0, m_viewH = 0;
    double m_zoom = 1.0;
    double m_centerX = 0.5, m_centerY = 0.5;

    // ── Hive dirty flag (triggers re-init) ──
    bool m_hiveDirty = true;

    // ── Bee tracking ──
    int m_activeBees = 0;  // number of active bees in SSBO

    // ── Parameters (sliders) ──
    std::vector<ParamDescriptor> m_params;
    void rebuildParams();

    // ── Initialization ──
    void initHive();        // set up initial 50x50 comb block with honey/brood
    void spawnBees();       // create starting colony (500 bees + queen)
    void updateFlowers();   // generate/regenerate flower patches

    // ── Per-tick CPU logic (Phases 2-4) ──
    void updateSeason();        // seasonal weather, temperature, rain
    void updateFlowerTick();    // per-tick flower regrowth + seasonal nectar
    void uploadFlowerData();    // re-upload flower UBO to GPU
    void updatePredators();     // wasp/bear attack logic
    void updateEvents();        // swarming, varroa, robbing
    void updateColonyStats();   // count bees, honey, brood, temperature
    void cpuTickLogic();        // orchestrate all per-tick CPU updates

    // ── Shader management ──
    void compileHiveUpdate();
    void compileBeeBehaviour();
    void compileComposite();
    void compositeDisplay(int w, int h);
    std::string m_lastError;

    // ── Texture management ──
    void allocateTextures();
    void freeTextures();
};

// ── Shader source builders (implemented in bee_shaders.cpp) ──

std::string buildBeeShaderPreamble(int hiveSize, int maxBees);
std::string buildHiveUpdateShaderBody();
std::string buildBeeBehaviourShaderBody();
std::string buildBeeCompositeShaderBody();
