#include "medieval_economy.h"
#include <imgui.h>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

// ── Base prices for each commodity ──────────────────────────────

static const float BASE_PRICES[NUM_COMMODITIES] = {
    1.0f,   // Wheat
    0.8f,   // Barley
    2.0f,   // Wool
    3.0f,   // Meat
    1.5f,   // Timber
    5.0f,   // Iron
    4.0f,   // Cloth
    8.0f,   // Tools
    2.0f,   // Stone
    1.2f,   // Fish
    1.0f,   // Ale
    10.0f   // Luxury
};

// Consumption rates per household per day
static constexpr float WHEAT_CONSUME   = 0.05f;
static constexpr float BARLEY_CONSUME  = 0.02f;
static constexpr float MEAT_CONSUME    = 0.01f;
static constexpr float FISH_CONSUME    = 0.01f;
static constexpr float CLOTH_CONSUME   = 0.001f;
static constexpr float TOOLS_DECAY     = 0.0005f;
static constexpr float ALE_CONSUME     = 0.005f;
static constexpr float TIMBER_CONSUME  = 0.002f;

// Population caps by type
static constexpr int POP_CAP_VILLAGE = 80;
static constexpr int POP_CAP_MARKET  = 500;
static constexpr int POP_CAP_CITY    = 2000;

// ── Constructor / Destructor ────────────────────────────────────

MedievalEconomy::MedievalEconomy() {
    m_terrainDirty = true;
    rebuildParams();
}

MedievalEconomy::~MedievalEconomy() {
    freeTextures();
    if (m_terrainTex) glDeleteTextures(1, &m_terrainTex);
    if (m_terrainProgram) glDeleteProgram(m_terrainProgram);
    if (m_compositeProgram) glDeleteProgram(m_compositeProgram);
    if (m_displayTex) glDeleteTextures(1, &m_displayTex);
    if (m_settlementSSBO) glDeleteBuffers(1, &m_settlementSSBO);
    if (m_roadSSBO) glDeleteBuffers(1, &m_roadSSBO);
    if (m_tradeSSBO) glDeleteBuffers(1, &m_tradeSSBO);
    if (m_tradeInfoSSBO) glDeleteBuffers(1, &m_tradeInfoSSBO);
    if (m_wealthSSBO) glDeleteBuffers(1, &m_wealthSSBO);
    if (m_feudalSSBO) glDeleteBuffers(1, &m_feudalSSBO);
    for (int i = 0; i < NUM_MED_LAYERS; i++) {
        if (m_layerProgram[i]) glDeleteProgram(m_layerProgram[i]);
    }
}

// ── Texture management ──────────────────────────────────────────

void MedievalEconomy::allocateTextures() {
    freeTextures();

    // Terrain texture (single, no ping-pong — generated once)
    if (!m_terrainTex) {
        glGenTextures(1, &m_terrainTex);
        glBindTexture(GL_TEXTURE_2D, m_terrainTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, m_gridRes, m_gridRes, 0,
                     GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);

    // Layer textures
    // Terrain (layer 0) and LandUse (layer 3): static, only need 1 texture
    // but we allocate both slots for uniformity — only one is used
    // Weather (layer 1) and Agriculture (layer 2): need ping-pong
    for (int layer = 0; layer < NUM_MED_LAYERS; layer++) {
        bool needsPingPong = (layer == (int)MedEconLayer::Weather ||
                              layer == (int)MedEconLayer::Agriculture);
        int count = needsPingPong ? 2 : 1;
        for (int i = 0; i < count; i++) {
            if (!m_layerTex[layer][i]) {
                glGenTextures(1, &m_layerTex[layer][i]);
            }
            glBindTexture(GL_TEXTURE_2D, m_layerTex[layer][i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, m_gridRes, m_gridRes, 0,
                         GL_RGBA, GL_FLOAT, zeros.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        // For layers that don't need ping-pong, alias second slot to first
        if (!needsPingPong) {
            m_layerTex[layer][1] = m_layerTex[layer][0];
        }
    }
}

void MedievalEconomy::freeTextures() {
    for (int layer = 0; layer < NUM_MED_LAYERS; layer++) {
        bool needsPingPong = (layer == (int)MedEconLayer::Weather ||
                              layer == (int)MedEconLayer::Agriculture);
        int count = needsPingPong ? 2 : 1;
        for (int i = 0; i < count; i++) {
            if (m_layerTex[layer][i]) {
                glDeleteTextures(1, &m_layerTex[layer][i]);
                m_layerTex[layer][i] = 0;
            }
        }
        // Clear the aliased second slot too
        if (!needsPingPong) {
            m_layerTex[layer][1] = 0;
        }
    }
}

// ── Parameters ──────────────────────────────────────────────────

void MedievalEconomy::rebuildParams() {
    m_params.clear();
    m_params.push_back({"seed", 0, 99999, 1066, (double)m_seed,
        "Random seed for terrain generation. 1066 = Battle of Hastings."});
    m_params.push_back({"highland_frac", 0.1, 0.5, 0.3, (double)m_highlandFrac,
        "Fraction of land that is hilly/mountainous. Higher values push the highland spine further south."});
    m_params.push_back({"river_count", 3, 15, 8, (double)m_riverCount,
        "Number of major river systems flowing from highlands to coast."});
    m_params.push_back({"fertility_grad", 0.0, 1.0, 0.7, (double)m_fertilityGrad,
        "Strength of the south-fertile, north-poor gradient. 1.0 = strong contrast."});
    m_params.push_back({"forest_init", 0.2, 0.8, 0.5, (double)m_forestInit,
        "Initial forest cover density. Higher = denser medieval woodlands."});
    m_params.push_back({"ore_density", 0.0, 0.3, 0.1, (double)m_oreDensity,
        "Fraction of highland terrain with mining potential (iron, tin, coal)."});
    m_params.push_back({"preseed_years", 0, 200, 50, (double)m_preseedYears,
        "Years to pre-simulate after terrain generation. 50 years reaches High Medieval state."});
    m_params.push_back({"ticks_per_frame", 1, 100, 1, (double)m_ticksPerFrame,
        "Simulation speed. Each tick = 1 day. Higher = faster time progression."});
}

void MedievalEconomy::setParam(const std::string& name, double value) {
    for (auto& p : m_params) {
        if (p.name == name) { p.value = value; break; }
    }
    if (name == "seed")            { m_seed = (int)value; m_terrainDirty = true; }
    else if (name == "highland_frac")  { m_highlandFrac = (float)value; m_terrainDirty = true; }
    else if (name == "river_count")    { m_riverCount = (int)value; m_terrainDirty = true; }
    else if (name == "fertility_grad") { m_fertilityGrad = (float)value; m_terrainDirty = true; }
    else if (name == "forest_init")    { m_forestInit = (float)value; m_terrainDirty = true; }
    else if (name == "ore_density")    { m_oreDensity = (float)value; m_terrainDirty = true; }
    else if (name == "preseed_years")  { m_preseedYears = (int)value; }
    else if (name == "ticks_per_frame") { m_ticksPerFrame = (int)value; }
}

void MedievalEconomy::reset() {
    m_tick = 0;
    m_dayOfYear = 0;
    m_year = 0;
    m_playing = false;
    m_terrainDirty = true;
    m_lastError.clear();
    m_settlements.clear();

    // Reset Phase 4 event state
    m_badHarvestQuadrant = -1;
    m_badHarvestTicks = 0;
    m_lastBadHarvestTick = 0;

    // Re-zero all layer textures
    if (m_layerTex[0][0]) {
        std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);
        for (int layer = 0; layer < NUM_MED_LAYERS; layer++) {
            for (int i = 0; i < 2; i++) {
                if (m_layerTex[layer][i]) {
                    glBindTexture(GL_TEXTURE_2D, m_layerTex[layer][i]);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_gridRes, m_gridRes,
                                    GL_RGBA, GL_FLOAT, zeros.data());
                }
            }
        }
    }
}

// ── step() — called by App when playing ─────────────────────────

void MedievalEconomy::step(double) {
    // Not used — simulation runs in dispatchCompute
}

// ── Settlement placement ────────────────────────────────────────

void MedievalEconomy::placeSettlements() {
    m_settlements.clear();

    // Read back terrain texture to CPU
    std::vector<float> terrain(m_gridRes * m_gridRes * 4);
    glBindTexture(GL_TEXTURE_2D, m_terrainTex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, terrain.data());

    // Helper to sample terrain at grid coordinates
    auto sampleTerrain = [&](int x, int y) -> std::array<float, 4> {
        int idx = (y * m_gridRes + x) * 4;
        if (idx < 0 || idx + 3 >= (int)terrain.size())
            return {0.0f, 0.0f, 0.0f, 0.0f};
        return {terrain[idx], terrain[idx + 1], terrain[idx + 2], terrain[idx + 3]};
    };

    // Classify cells
    struct CellInfo {
        int x, y;
        float elevation;   // R
        float fertility;   // G
        float geology;     // B (0=none, 0.33=iron, 0.66=tin, 1.0=coal)
        float forest;      // A
        bool isLand;
        bool isCoast;
        bool isRiver;
        bool isHighland;
    };

    std::vector<CellInfo> coastCells, riverCells, fertileCells, oreCells, allLandCells;

    for (int y = 0; y < m_gridRes; y++) {
        for (int x = 0; x < m_gridRes; x++) {
            auto t = sampleTerrain(x, y);
            CellInfo cell;
            cell.x = x;
            cell.y = y;
            cell.elevation = t[0];
            cell.fertility = t[1];
            cell.geology = t[2];
            cell.forest = t[3];
            cell.isLand = (t[0] > 0.01f);      // elevation > ~0 means land
            cell.isHighland = (t[0] > 0.4f);    // higher elevation
            cell.isRiver = false;                // rivers encoded in terrain shader
            cell.isCoast = false;

            if (!cell.isLand) continue;

            allLandCells.push_back(cell);

            // Check coastline: land cell adjacent to water
            bool adjacentWater = false;
            for (int dy = -2; dy <= 2 && !adjacentWater; dy++) {
                for (int dx = -2; dx <= 2 && !adjacentWater; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    int nx = x + dx, ny = y + dy;
                    if (nx >= 0 && nx < m_gridRes && ny >= 0 && ny < m_gridRes) {
                        auto nt = sampleTerrain(nx, ny);
                        if (nt[0] < 0.01f) adjacentWater = true;
                    }
                }
            }
            cell.isCoast = adjacentWater;

            // River detection: low elevation cells with high fertility in valleys
            // (rivers carved into terrain produce low-elevation high-fertility corridors)
            cell.isRiver = (cell.elevation > 0.01f && cell.elevation < 0.15f &&
                            cell.fertility > 0.5f);

            if (cell.isCoast) coastCells.push_back(cell);
            if (cell.isRiver) riverCells.push_back(cell);
            if (cell.fertility > 0.2f && !cell.isHighland) fertileCells.push_back(cell);
            if (cell.geology > 0.1f && cell.isHighland) oreCells.push_back(cell);
        }
    }

    // Helper: check minimum distance from existing settlements
    auto minDistToExisting = [&](glm::vec2 pos) -> float {
        float minD = 1e9f;
        for (const auto& s : m_settlements) {
            float d = glm::length(s.pos - pos);
            if (d < minD) minD = d;
        }
        return minD;
    };

    // Helper: create a settlement with default values
    auto makeSettlement = [&](int cx, int cy, int type) -> Settlement {
        Settlement s;
        s.pos = glm::vec2((float)cx / m_gridRes, (float)cy / m_gridRes);
        s.type = type;

        // Initial population by type
        switch (type) {
            case 0: s.population = 10;  break; // village
            case 1: s.population = 50;  break; // market town
            case 2: s.population = 200; break; // city
            case 3: s.population = 30;  break; // port
            case 4: s.population = 20;  break; // mine
            default: s.population = 10; break;
        }

        // Initialize goods to small starting amounts
        for (int i = 0; i < NUM_COMMODITIES; i++) {
            s.goods[i] = (float)s.population * 5.0f; // 5 days of base supply
            s.prices[i] = BASE_PRICES[i];
        }

        s.money = (float)s.population * 10.0f;

        // Skills from type
        s.skills[0] = 0.3f; // farming
        s.skills[1] = 0.1f; // crafting
        s.skills[2] = 0.1f; // trading
        s.skills[3] = 0.1f; // military

        switch (type) {
            case 0: // village: good farming
                s.skills[0] = 0.5f;
                break;
            case 1: // market: trading focus
                s.skills[0] = 0.4f;
                s.skills[2] = 0.4f;
                break;
            case 2: // city: well-rounded
                s.skills[0] = 0.3f;
                s.skills[1] = 0.4f;
                s.skills[2] = 0.5f;
                s.skills[3] = 0.3f;
                break;
            case 3: // port: trading + fishing
                s.skills[0] = 0.2f;
                s.skills[2] = 0.5f;
                break;
            case 4: // mine: crafting focus
                s.skills[1] = 0.5f;
                break;
        }

        s.culture = (type == 2) ? 0.5f : 0.1f;
        s.health = 0.7f;
        s.lord = -1;
        s.taxRate = 0.1f;

        for (int i = 0; i < 5; i++) s.buildings[i] = 0.0f;
        if (type == 2) {
            s.buildings[0] = 0.5f; // church
            s.buildings[3] = 0.5f; // market hall
            s.buildings[4] = 0.3f; // walls
        } else if (type == 1) {
            s.buildings[0] = 0.2f; // church
            s.buildings[3] = 0.3f; // market hall
        }

        s.isRiverPort = false;
        s.isCoastalPort = (type == 3);

        return s;
    };

    float minSpacing = 8.0f / m_gridRes;

    // 1. Place ~15 coastal ports at natural harbours
    {
        // Sort coast cells by fertility (good harbours have fertile hinterland)
        auto sorted = coastCells;
        std::sort(sorted.begin(), sorted.end(),
            [](const CellInfo& a, const CellInfo& b) { return a.fertility > b.fertility; });

        int placed = 0;
        for (const auto& c : sorted) {
            if (placed >= 15) break;
            glm::vec2 pos((float)c.x / m_gridRes, (float)c.y / m_gridRes);
            if (minDistToExisting(pos) < minSpacing) continue;
            m_settlements.push_back(makeSettlement(c.x, c.y, 3)); // port
            placed++;
        }
    }

    // 2. Place ~5 mining settlements near ore deposits
    {
        auto sorted = oreCells;
        std::sort(sorted.begin(), sorted.end(),
            [](const CellInfo& a, const CellInfo& b) { return a.geology > b.geology; });

        int placed = 0;
        for (const auto& c : sorted) {
            if (placed >= 5) break;
            glm::vec2 pos((float)c.x / m_gridRes, (float)c.y / m_gridRes);
            if (minDistToExisting(pos) < minSpacing) continue;
            m_settlements.push_back(makeSettlement(c.x, c.y, 4)); // mine
            placed++;
        }
    }

    // 3. Place ~20 market towns at fertile areas (preferring river crossings)
    {
        auto sorted = fertileCells.empty() ? allLandCells : fertileCells;
        std::sort(sorted.begin(), sorted.end(),
            [](const CellInfo& a, const CellInfo& b) {
                float scoreA = a.fertility + (a.isRiver ? 0.5f : 0.0f);
                float scoreB = b.fertility + (b.isRiver ? 0.5f : 0.0f);
                return scoreA > scoreB;
            });

        int placed = 0;
        for (const auto& c : sorted) {
            if (placed >= 20) break;
            glm::vec2 pos((float)c.x / m_gridRes, (float)c.y / m_gridRes);
            if (minDistToExisting(pos) < minSpacing * 2.0f) continue; // market towns spaced further
            m_settlements.push_back(makeSettlement(c.x, c.y, 1)); // market
            placed++;
        }
    }

    // 4. Place ~3 cities at major positions (most fertile + well-connected)
    {
        auto sorted = fertileCells.empty() ? allLandCells : fertileCells;
        std::sort(sorted.begin(), sorted.end(),
            [](const CellInfo& a, const CellInfo& b) {
                float scoreA = a.fertility * 2.0f + (a.isRiver ? 1.0f : 0.0f);
                float scoreB = b.fertility * 2.0f + (b.isRiver ? 1.0f : 0.0f);
                return scoreA > scoreB;
            });

        int placed = 0;
        for (const auto& c : sorted) {
            if (placed >= 3) break;
            glm::vec2 pos((float)c.x / m_gridRes, (float)c.y / m_gridRes);
            if (minDistToExisting(pos) < minSpacing * 3.0f) continue; // cities well-separated
            m_settlements.push_back(makeSettlement(c.x, c.y, 2)); // city
            placed++;
        }
    }

    // 5. Fill remaining with ~150 villages in fertile areas
    {
        // Use all land cells if no fertile cells found
        auto candidates = fertileCells.empty() ? allLandCells : fertileCells;
        // Simple pseudo-shuffle using seed
        if (candidates.size() > 1) {
            for (size_t i = candidates.size() - 1; i > 0; i--) {
                size_t j = ((size_t)m_seed * 2654435761u + i) % (i + 1);
                std::swap(candidates[i], candidates[j]);
            }
        }

        int placed = 0;
        for (const auto& c : candidates) {
            if (placed >= 150) break;
            glm::vec2 pos((float)c.x / m_gridRes, (float)c.y / m_gridRes);
            if (minDistToExisting(pos) < minSpacing) continue;
            m_settlements.push_back(makeSettlement(c.x, c.y, 0)); // village
            placed++;
        }
    }

    // Mark river ports: settlements near river cells
    for (auto& s : m_settlements) {
        int sx = (int)(s.pos.x * m_gridRes);
        int sy = (int)(s.pos.y * m_gridRes);
        for (int dy = -3; dy <= 3 && !s.isRiverPort; dy++) {
            for (int dx = -3; dx <= 3 && !s.isRiverPort; dx++) {
                int nx = sx + dx, ny = sy + dy;
                if (nx >= 0 && nx < m_gridRes && ny >= 0 && ny < m_gridRes) {
                    auto t = sampleTerrain(nx, ny);
                    // River cells: low elevation, high fertility corridor
                    if (t[0] > 0.01f && t[0] < 0.15f && t[1] > 0.5f) {
                        s.isRiverPort = true;
                    }
                }
            }
        }
    }

    // Assign feudal lords: cities control nearby market towns,
    // market towns control nearby villages
    for (size_t i = 0; i < m_settlements.size(); i++) {
        if (m_settlements[i].type == 2) { // city
            // Find nearby market towns
            for (size_t j = 0; j < m_settlements.size(); j++) {
                if (m_settlements[j].type == 1) {
                    float d = glm::length(m_settlements[i].pos - m_settlements[j].pos);
                    if (d < 0.15f && m_settlements[j].lord < 0) {
                        m_settlements[j].lord = (int)i;
                    }
                }
            }
        }
    }
    for (size_t i = 0; i < m_settlements.size(); i++) {
        if (m_settlements[i].type == 1) { // market town
            for (size_t j = 0; j < m_settlements.size(); j++) {
                if (m_settlements[j].type == 0) { // village
                    float d = glm::length(m_settlements[i].pos - m_settlements[j].pos);
                    if (d < 0.08f && m_settlements[j].lord < 0) {
                        m_settlements[j].lord = (int)i;
                    }
                }
            }
        }
    }
}

// ── Road network generation ─────────────────────────────────────

void MedievalEconomy::generateRoads() {
    if (m_settlements.empty()) return;

    int n = (int)m_settlements.size();

    for (int i = 0; i < n; i++) {
        m_settlements[i].connections.clear();
        m_settlements[i].roadQuality.clear();
    }

    // For each settlement, connect to 2-4 nearest neighbours
    // Simple Euclidean distance for Phase 1 (no pathfinding)
    for (int i = 0; i < n; i++) {
        // Compute distances to all other settlements
        struct Neighbour {
            int idx;
            float dist;
        };
        std::vector<Neighbour> neighbours;
        neighbours.reserve(n);

        for (int j = 0; j < n; j++) {
            if (j == i) continue;
            float d = glm::length(m_settlements[i].pos - m_settlements[j].pos);
            neighbours.push_back({j, d});
        }

        // Sort by distance
        std::sort(neighbours.begin(), neighbours.end(),
            [](const Neighbour& a, const Neighbour& b) { return a.dist < b.dist; });

        // Number of connections depends on settlement type
        int maxConn;
        switch (m_settlements[i].type) {
            case 2: maxConn = 4; break; // city: well connected
            case 1: maxConn = 3; break; // market town
            case 3: maxConn = 3; break; // port
            default: maxConn = 2; break; // village, mine
        }

        int connected = 0;
        for (const auto& nb : neighbours) {
            if (connected >= maxConn) break;
            // Skip if too far (max ~20% of map)
            if (nb.dist > 0.2f) break;

            // Check if already connected (from the other side)
            bool alreadyConnected = false;
            for (int c : m_settlements[i].connections) {
                if (c == nb.idx) { alreadyConnected = true; break; }
            }
            if (alreadyConnected) { connected++; continue; }

            // Determine road quality based on settlement types
            int typeA = m_settlements[i].type;
            int typeB = m_settlements[nb.idx].type;
            int maxType = std::max(typeA, typeB);

            float quality;
            if (maxType >= 2) {
                quality = 0.8f; // stone road between cities
            } else if (maxType >= 1) {
                quality = 0.5f; // maintained road between market towns
            } else {
                quality = 0.2f; // dirt track between villages
            }

            // River route bonus
            if ((m_settlements[i].isRiverPort && m_settlements[nb.idx].isRiverPort)) {
                quality = std::max(quality, 1.0f); // river route
            }

            // Add connection in both directions
            m_settlements[i].connections.push_back(nb.idx);
            m_settlements[i].roadQuality.push_back(quality);
            m_settlements[nb.idx].connections.push_back(i);
            m_settlements[nb.idx].roadQuality.push_back(quality);

            connected++;
        }
    }
}

// ── Shader compilation ──────────────────────────────────────────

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
        std::cerr << "[MedievalEconomy] GLSL error:\n" << buf
                  << "\n--- Source ---\n" << src << "\n";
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
        std::cerr << "[MedievalEconomy] Link error:\n" << buf << "\n";
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

void MedievalEconomy::compileTerrain() {
    if (m_terrainProgram) { glDeleteProgram(m_terrainProgram); m_terrainProgram = 0; }
    std::string src = buildMedShaderPreamble(m_gridRes) + buildMedTerrainShaderBody();
    m_terrainProgram = compileComputeShader(src, m_lastError);
}

void MedievalEconomy::compileLayer(MedEconLayer id) {
    int i = (int)id;
    if (m_layerProgram[i]) { glDeleteProgram(m_layerProgram[i]); m_layerProgram[i] = 0; }

    std::string body;
    switch (id) {
        case MedEconLayer::Weather:     body = buildMedWeatherShaderBody(); break;
        case MedEconLayer::Agriculture: body = buildMedAgricultureShaderBody(); break;
        case MedEconLayer::LandUse:     body = buildMedLandUseShaderBody(); break;
        case MedEconLayer::Terrain:     return; // terrain has its own program
        default: return;
    }

    std::string src = buildMedShaderPreamble(m_gridRes) + body;
    m_layerProgram[i] = compileComputeShader(src, m_lastError);
}

void MedievalEconomy::compileComposite() {
    if (m_compositeProgram) { glDeleteProgram(m_compositeProgram); m_compositeProgram = 0; }
    std::string src = buildMedShaderPreamble(m_gridRes) + buildMedCompositeShaderBody();
    m_compositeProgram = compileComputeShader(src, m_lastError);
}

// ── Terrain dispatch ────────────────────────────────────────────

void MedievalEconomy::dispatchTerrain() {
    if (!m_terrainProgram) return;
    glUseProgram(m_terrainProgram);
    glBindImageTexture(0, m_terrainTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_grid_res"), m_gridRes);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_seed"), m_seed);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_highland_frac"), m_highlandFrac);
    glUniform1i(glGetUniformLocation(m_terrainProgram, "u_river_count"), m_riverCount);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_coast_rough"), m_coastRough);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_fertility_grad"), m_fertilityGrad);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_forest_init"), m_forestInit);
    glUniform1f(glGetUniformLocation(m_terrainProgram, "u_ore_density"), m_oreDensity);
    glDispatchCompute((m_gridRes + 15) / 16, (m_gridRes + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
}

// ── Layer dispatch ──────────────────────────────────────────────

void MedievalEconomy::dispatchLayer(MedEconLayer id) {
    int i = (int)id;
    if (!m_layerProgram[i]) return;

    glUseProgram(m_layerProgram[i]);
    glBindImageTexture(0, layerWriteTex(id), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);

    // Bind terrain at unit 1
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_terrainTex);
    glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_terrain"), 1);
    glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_grid_res"), m_gridRes);

    int texUnit = 2;

    if (id == MedEconLayer::Weather) {
        // Previous weather state for ping-pong
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layerReadTex(MedEconLayer::Weather));
        glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_weather_prev"), texUnit++);

        // Day of year for seasonal cycle
        glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_day_of_year"), m_dayOfYear);
    }
    else if (id == MedEconLayer::Agriculture) {
        // Previous agriculture state
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layerReadTex(MedEconLayer::Agriculture));
        glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_agri_prev"), texUnit++);

        // Weather for temperature/rain
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, layerReadTex(MedEconLayer::Weather));
        glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_weather"), texUnit++);

        // Day of year for planting/harvest cycle
        glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_day_of_year"), m_dayOfYear);
        glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_year"), m_year);
    }
    else if (id == MedEconLayer::LandUse) {
        // Settlement data would be uploaded here as a uniform buffer
        // For Phase 1, land use is driven by terrain + settlement proximity
        glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_settlement_count"),
                     (int)m_settlements.size());

        // Upload settlement positions as uniform array (up to 256)
        int maxSettlements = std::min((int)m_settlements.size(), 256);
        std::vector<float> posData(maxSettlements * 4, 0.0f);
        for (int s = 0; s < maxSettlements; s++) {
            posData[s * 4 + 0] = m_settlements[s].pos.x;
            posData[s * 4 + 1] = m_settlements[s].pos.y;
            posData[s * 4 + 2] = (float)m_settlements[s].type;
            posData[s * 4 + 3] = (float)m_settlements[s].population;
        }
        GLint loc = glGetUniformLocation(m_layerProgram[i], "u_settlements");
        if (loc >= 0) {
            glUniform4fv(loc, maxSettlements, posData.data());
        }
    }

    glUniform1i(glGetUniformLocation(m_layerProgram[i], "u_tick"), m_tick);

    glDispatchCompute((m_gridRes + 15) / 16, (m_gridRes + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);

    // Swap ping-pong for layers that use it
    if (id == MedEconLayer::Weather || id == MedEconLayer::Agriculture) {
        layerSwap(id);
    }
}

// ── Display compositing ─────────────────────────────────────────

void MedievalEconomy::compositeDisplay(int w, int h) {
    if (!m_compositeProgram) return;

    // Ensure display texture matches viewport
    if (m_viewW != w || m_viewH != h || !m_displayTex) {
        if (m_displayTex) glDeleteTextures(1, &m_displayTex);
        glGenTextures(1, &m_displayTex);
        glBindTexture(GL_TEXTURE_2D, m_displayTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_viewW = w;
        m_viewH = h;
    }

    glUseProgram(m_compositeProgram);
    glBindImageTexture(0, m_displayTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);

    // Terrain
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_terrainTex);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_terrain"), 1);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_grid_res"), m_gridRes);

    // Weather
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, layerReadTex(MedEconLayer::Weather));
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_weather"), 2);

    // Agriculture
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, layerReadTex(MedEconLayer::Agriculture));
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_agriculture"), 3);

    // Land use
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, layerReadTex(MedEconLayer::LandUse));
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_land_use"), 4);

    // Colormap
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_1D, m_colormap.texture());
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_colormap"), 5);

    // Display mode and viewport
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_display_mode"),
                 (int)m_displayMode);
    glUniform2i(glGetUniformLocation(m_compositeProgram, "u_resolution"), w, h);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_tick"), m_tick);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_day_of_year"), m_dayOfYear);

    // Camera uniforms
    float orbitRad = m_camOrbit * 3.14159265f / 180.0f;
    float tiltRad = m_camTilt * 3.14159265f / 180.0f;
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_view3d"), m_view3D ? 1 : 0);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_cam_orbit"), orbitRad);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_cam_tilt"), tiltRad);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_cam_dist"), m_camDist);
    glUniform1f(glGetUniformLocation(m_compositeProgram, "u_cam_height"), m_camHeight);

    // Upload settlement/road/trade data via SSBOs (uniform arrays exceeded GL limits)
    int maxSettlements = std::min((int)m_settlements.size(), 256);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_settlement_count"), maxSettlements);

    // Settlement positions SSBO
    {
        std::vector<float> data(maxSettlements * 4, 0.0f);
        for (int s = 0; s < maxSettlements; s++) {
            data[s*4+0] = m_settlements[s].pos.x;
            data[s*4+1] = m_settlements[s].pos.y;
            data[s*4+2] = (float)m_settlements[s].type;
            data[s*4+3] = (float)m_settlements[s].population;
        }
        if (!m_settlementSSBO) glGenBuffers(1, &m_settlementSSBO);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_settlementSSBO);
        glBufferData(GL_SHADER_STORAGE_BUFFER, data.size()*sizeof(float), data.data(), GL_DYNAMIC_DRAW);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_settlementSSBO);
    }

    // Road segments SSBO
    std::vector<float> roadData;
    roadData.reserve(512 * 4);
    int roadCount = 0;
    for (int s = 0; s < maxSettlements && roadCount < 512; s++) {
        for (size_t c = 0; c < m_settlements[s].connections.size() && roadCount < 512; c++) {
            int dest = m_settlements[s].connections[c];
            if (dest < s) continue;
            if (dest >= maxSettlements) continue;
            roadData.push_back(m_settlements[s].pos.x);
            roadData.push_back(m_settlements[s].pos.y);
            roadData.push_back(m_settlements[dest].pos.x);
            roadData.push_back(m_settlements[dest].pos.y);
            roadCount++;
        }
    }
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_road_count"), roadCount);
    if (!m_roadSSBO) glGenBuffers(1, &m_roadSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_roadSSBO);
    if (roadCount > 0)
        glBufferData(GL_SHADER_STORAGE_BUFFER, roadData.size()*sizeof(float), roadData.data(), GL_DYNAMIC_DRAW);
    else
        glBufferData(GL_SHADER_STORAGE_BUFFER, 16, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_roadSSBO);

    // Trade flow SSBOs
    int maxFlows = std::min((int)m_tradeFlows.size(), 256);
    glUniform1i(glGetUniformLocation(m_compositeProgram, "u_trade_count"), maxFlows);
    {
        std::vector<float> segData(std::max(maxFlows, 1) * 4, 0.0f);
        std::vector<float> infoData(std::max(maxFlows, 1) * 4, 0.0f);
        for (int t = 0; t < maxFlows; t++) {
            const auto& tf = m_tradeFlows[t];
            if (tf.srcIdx >= 0 && tf.srcIdx < (int)m_settlements.size() &&
                tf.dstIdx >= 0 && tf.dstIdx < (int)m_settlements.size()) {
                segData[t*4+0] = m_settlements[tf.srcIdx].pos.x;
                segData[t*4+1] = m_settlements[tf.srcIdx].pos.y;
                segData[t*4+2] = m_settlements[tf.dstIdx].pos.x;
                segData[t*4+3] = m_settlements[tf.dstIdx].pos.y;
                infoData[t*4+0] = tf.volume;
                infoData[t*4+1] = tf.direction;
            }
        }
        if (!m_tradeSSBO) glGenBuffers(1, &m_tradeSSBO);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_tradeSSBO);
        glBufferData(GL_SHADER_STORAGE_BUFFER, segData.size()*sizeof(float), segData.data(), GL_DYNAMIC_DRAW);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_tradeSSBO);

        if (!m_tradeInfoSSBO) glGenBuffers(1, &m_tradeInfoSSBO);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_tradeInfoSSBO);
        glBufferData(GL_SHADER_STORAGE_BUFFER, infoData.size()*sizeof(float), infoData.data(), GL_DYNAMIC_DRAW);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_tradeInfoSSBO);
    }

    // Wealth SSBO
    {
        std::vector<float> data(maxSettlements * 4, 0.0f);
        for (int s = 0; s < maxSettlements; s++) {
            data[s*4+0] = m_settlements[s].pos.x;
            data[s*4+1] = m_settlements[s].pos.y;
            data[s*4+2] = m_settlements[s].money;
        }
        if (!m_wealthSSBO) glGenBuffers(1, &m_wealthSSBO);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_wealthSSBO);
        glBufferData(GL_SHADER_STORAGE_BUFFER, data.size()*sizeof(float), data.data(), GL_DYNAMIC_DRAW);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_wealthSSBO);
    }

    // Feudal SSBO (Phase 3): xy=position, z=lord_index, w=type
    {
        std::vector<float> data(maxSettlements * 4, 0.0f);
        for (int s = 0; s < maxSettlements; s++) {
            data[s*4+0] = m_settlements[s].pos.x;
            data[s*4+1] = m_settlements[s].pos.y;
            data[s*4+2] = (float)m_settlements[s].lord;
            data[s*4+3] = (float)m_settlements[s].type;
        }
        if (!m_feudalSSBO) glGenBuffers(1, &m_feudalSSBO);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_feudalSSBO);
        glBufferData(GL_SHADER_STORAGE_BUFFER, data.size()*sizeof(float), data.data(), GL_DYNAMIC_DRAW);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, m_feudalSSBO);
    }

    glDispatchCompute((w + 15) / 16, (h + 15) / 16, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    glActiveTexture(GL_TEXTURE0);
}

// ── Main dispatch (called every frame) ──────────────────────────

void MedievalEconomy::dispatchCompute(int w, int h) {
    if (!m_colormapReady) {
        m_colormap.init();
        m_colormapReady = true;
    }

    // First-time setup: allocate textures, compile shaders
    if (!m_terrainTex) {
        // First-time setup
        allocateTextures();
        compileTerrain();
        compileLayer(MedEconLayer::Weather);
        compileLayer(MedEconLayer::Agriculture);
        compileLayer(MedEconLayer::LandUse);
        compileComposite();
    }

    // Regenerate terrain if dirty (seed changed, etc.)
    if (m_terrainDirty && m_terrainProgram) {
        dispatchTerrain();
        m_terrainDirty = false;
        m_tick = 0;
        m_dayOfYear = 0;
        m_year = 0;

        // Re-zero layer textures
        std::vector<float> zeros(m_gridRes * m_gridRes * 4, 0.0f);
        for (int layer = 0; layer < NUM_MED_LAYERS; layer++) {
            for (int p = 0; p < 2; p++) {
                if (m_layerTex[layer][p]) {
                    glBindTexture(GL_TEXTURE_2D, m_layerTex[layer][p]);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_gridRes, m_gridRes,
                                    GL_RGBA, GL_FLOAT, zeros.data());
                }
            }
        }

        // Place settlements on the new terrain
        placeSettlements();
        generateRoads();

        // Initialize upgrade progress tracking (Phase 3)
        m_upgradeProgress.assign(m_settlements.size(), 0);

        // Dispatch initial land use
        dispatchLayer(MedEconLayer::LandUse);

        // Start pre-seeding
        m_preseedTicks = m_preseedYears * 365;
        m_preseeding = (m_preseedTicks > 0);
        m_preseedProgress = 0;
    }

    // Pre-seeding: run many ticks per frame without full compositing
    if (m_preseeding) {
        int batchSize = 500; // ticks per frame during preseed
        int remaining = m_preseedTicks - m_preseedProgress;
        int toRun = std::min(batchSize, remaining);

        for (int t = 0; t < toRun; t++) {
            // Weather: every tick
            dispatchLayer(MedEconLayer::Weather);

            // Agriculture: every 10 ticks
            if (m_tick % 10 == 0) {
                dispatchLayer(MedEconLayer::Agriculture);
            }

            // Land use: every 50 ticks
            if (m_tick % 50 == 0) {
                dispatchLayer(MedEconLayer::LandUse);
            }

            // Economic tick (CPU)
            economicTick();

            // Advance clock
            m_tick++;
            m_dayOfYear = m_tick % 365;
            m_year = m_tick / 365;
        }

        m_preseedProgress += toRun;
        if (m_preseedProgress >= m_preseedTicks) {
            m_preseeding = false;
            m_playing = false;
        }

        // Still composite so user sees progress
        compositeDisplay(w, h);
        return;
    }

    // Normal simulation: advance if playing
    if (m_playing) {
        for (int t = 0; t < m_ticksPerFrame; t++) {
            // Weather: every tick
            dispatchLayer(MedEconLayer::Weather);

            // Agriculture: every 10 ticks
            if (m_tick % 10 == 0) {
                dispatchLayer(MedEconLayer::Agriculture);
            }

            // Land use: every 50 ticks
            if (m_tick % 50 == 0) {
                dispatchLayer(MedEconLayer::LandUse);
            }

            // Economic tick (CPU)
            economicTick();

            // Advance clock
            m_tick++;
            m_dayOfYear = m_tick % 365;
            m_year = m_tick / 365;
        }
    }

    // Always composite the display
    compositeDisplay(w, h);
}

// ── Public tick for testing ─────────────────────────────────────

void MedievalEconomy::advanceTick() {
    // Weather: every tick
    dispatchLayer(MedEconLayer::Weather);

    // Agriculture: every 10 ticks
    if (m_tick % 10 == 0) {
        dispatchLayer(MedEconLayer::Agriculture);
    }

    // Land use: every 50 ticks
    if (m_tick % 50 == 0) {
        dispatchLayer(MedEconLayer::LandUse);
    }

    // Economic tick
    economicTick();

    // Advance clock
    m_tick++;
    m_dayOfYear = m_tick % 365;
    m_year = m_tick / 365;
}

// ── Economic tick (CPU) ─────────────────────────────────────────

void MedievalEconomy::economicTick() {
    if (m_settlements.empty()) return;

    // Read back agriculture and weather textures for yield estimation
    // (Only do this every 10 ticks to avoid GPU->CPU stalls)
    static int lastReadTick = -10;
    static std::vector<float> agriData;
    static std::vector<float> weatherData;

    bool doReadback = (m_tick - lastReadTick >= 10);
    if (doReadback) {
        lastReadTick = m_tick;
        agriData.resize(m_gridRes * m_gridRes * 4);
        weatherData.resize(m_gridRes * m_gridRes * 4);

        glBindTexture(GL_TEXTURE_2D, layerReadTex(MedEconLayer::Agriculture));
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, agriData.data());

        glBindTexture(GL_TEXTURE_2D, layerReadTex(MedEconLayer::Weather));
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, weatherData.data());
    }

    // ── Production phase: for each settlement, accumulate goods from surroundings ──
    for (auto& s : m_settlements) {
        int sx = (int)(s.pos.x * m_gridRes);
        int sy = (int)(s.pos.y * m_gridRes);
        int radius = 5 + s.type * 2;

        float foodProduced = 0.0f;
        float weatherQuality = 0.0f;
        int cellCount = 0;

        for (int dy = -radius; dy <= radius; dy++) {
            for (int dx = -radius; dx <= radius; dx++) {
                int px = sx + dx, py = sy + dy;
                if (px < 0 || px >= m_gridRes || py < 0 || py >= m_gridRes) continue;
                int idx = (py * m_gridRes + px) * 4;

                if (!agriData.empty() && idx + 3 < (int)agriData.size()) {
                    float yield = agriData[idx + 2];
                    foodProduced += yield;
                }

                if (!weatherData.empty() && idx + 3 < (int)weatherData.size()) {
                    float temp = weatherData[idx + 0];
                    float rain = weatherData[idx + 1];
                    float tempFactor = std::max(0.0f, 1.0f - std::abs(temp - 17.0f) / 20.0f);
                    float rainFactor = std::max(0.0f, std::min(1.0f, rain / 3.0f));
                    weatherQuality += tempFactor * rainFactor;
                    cellCount++;
                }
            }
        }

        if (cellCount > 0) {
            weatherQuality /= cellCount;
        } else {
            weatherQuality = 0.5f;
        }

        float effectiveFood = foodProduced * (0.5f + weatherQuality * 0.5f)
                              * (0.5f + s.skills[0] * 0.5f);

        // Fishing bonus for ports
        if (s.isCoastalPort || s.isRiverPort) {
            s.goods[(int)Commodity::Fish] += s.population * 0.05f;
        }

        // Distribute food production across grains
        s.goods[(int)Commodity::Wheat] += effectiveFood * 0.06f;
        s.goods[(int)Commodity::Barley] += effectiveFood * 0.03f;
    }

    // ── Phase 2 economic phases ──
    // Clear trade flows for this tick
    m_tradeFlows.clear();

    // 1. Market price discovery
    marketPriceDiscovery();

    // 2. Village-to-market trade
    villageToMarketTrade();

    // 3. Inter-market trade
    interMarketTrade();

    // 4. Coastal/river trade
    coastalRiverTrade();

    // 5. Craft goods (Phase 3)
    craftGoods();

    // 6. Full consumption model
    fullConsumption();

    // 7. Population model
    populationModel();

    // 8. Building construction (Phase 3)
    buildInfrastructure();

    // 9. Lord spending & tax collection (monthly, Phase 3)
    if (m_tick % 30 == 0) {
        lordSpending();
    }

    // 10. Settlement upgrades (Phase 3)
    checkUpgrades();

    // 11. Social phase: knowledge/skill spread + culture (Phase 4)
    if (m_tick % 30 == 0) {
        socialPhase();
    }

    // 12. Disease phase (Phase 4)
    diseasePhase();

    // 13. Events (Phase 4)
    checkEvents();

    // Prevent goods from going negative
    for (auto& s : m_settlements) {
        for (int g = 0; g < NUM_COMMODITIES; g++) {
            s.goods[g] = std::max(0.0f, s.goods[g]);
        }
    }
}

// ── 1. Market Price Discovery ──────────────────────────────────────

void MedievalEconomy::marketPriceDiscovery() {
    for (auto& s : m_settlements) {
        // Only market towns and above run price discovery
        if (s.type < 1) continue;

        for (int g = 0; g < NUM_COMMODITIES; g++) {
            // Supply = stored quantity (incoming from villages added during trade)
            float supply = s.goods[g];

            // Demand = population * consumption rate (use food rates for food, etc.)
            float consumptionRate = 0.01f; // default
            switch (g) {
                case (int)Commodity::Wheat:  consumptionRate = WHEAT_CONSUME; break;
                case (int)Commodity::Barley: consumptionRate = BARLEY_CONSUME; break;
                case (int)Commodity::Meat:   consumptionRate = MEAT_CONSUME; break;
                case (int)Commodity::Fish:   consumptionRate = FISH_CONSUME; break;
                case (int)Commodity::Cloth:  consumptionRate = CLOTH_CONSUME; break;
                case (int)Commodity::Tools:  consumptionRate = TOOLS_DECAY; break;
                case (int)Commodity::Ale:    consumptionRate = ALE_CONSUME; break;
                case (int)Commodity::Timber: consumptionRate = TIMBER_CONSUME; break;
                default: consumptionRate = 0.005f; break;
            }

            float demand = s.population * consumptionRate;

            // Price = base_price * sqrt(demand / max(supply, 0.1))
            float ratio = demand / std::max(supply, 0.1f);
            float price = BASE_PRICES[g] * std::sqrt(ratio);

            // Clamp to [base*0.2, base*5.0]
            float lo = BASE_PRICES[g] * 0.2f;
            float hi = BASE_PRICES[g] * 5.0f;
            price = std::max(lo, std::min(hi, price));

            s.prices[g] = price;
        }
    }

    // Villages inherit prices from nearest market (approximation)
    for (auto& s : m_settlements) {
        if (s.type != 0) continue;
        // Find nearest connected market
        int nearestMarket = -1;
        float nearestDist = 1e9f;
        for (size_t c = 0; c < s.connections.size(); c++) {
            int ci = s.connections[c];
            if (ci >= 0 && ci < (int)m_settlements.size() && m_settlements[ci].type >= 1) {
                float d = glm::length(s.pos - m_settlements[ci].pos);
                if (d < nearestDist) {
                    nearestDist = d;
                    nearestMarket = ci;
                }
            }
        }
        if (nearestMarket >= 0) {
            for (int g = 0; g < NUM_COMMODITIES; g++) {
                s.prices[g] = m_settlements[nearestMarket].prices[g];
            }
        }
    }
}

// ── 2. Village-to-Market Trade ─────────────────────────────────────

void MedievalEconomy::villageToMarketTrade() {
    for (size_t vi = 0; vi < m_settlements.size(); vi++) {
        auto& village = m_settlements[vi];
        if (village.type != 0) continue; // only villages sell to markets

        // Find nearest connected market
        int nearestMarket = -1;
        float nearestDist = 1e9f;
        for (size_t c = 0; c < village.connections.size(); c++) {
            int ci = village.connections[c];
            if (ci >= 0 && ci < (int)m_settlements.size() && m_settlements[ci].type >= 1) {
                float d = glm::length(village.pos - m_settlements[ci].pos);
                if (d < nearestDist) {
                    nearestDist = d;
                    nearestMarket = ci;
                }
            }
        }
        if (nearestMarket < 0) continue;

        auto& market = m_settlements[nearestMarket];

        float totalTradeVolume = 0.0f;

        for (int g = 0; g < NUM_COMMODITIES; g++) {
            // Consumption rate for this good
            float consumptionRate = 0.01f;
            switch (g) {
                case (int)Commodity::Wheat:  consumptionRate = WHEAT_CONSUME; break;
                case (int)Commodity::Barley: consumptionRate = BARLEY_CONSUME; break;
                case (int)Commodity::Meat:   consumptionRate = MEAT_CONSUME; break;
                case (int)Commodity::Fish:   consumptionRate = FISH_CONSUME; break;
                case (int)Commodity::Cloth:  consumptionRate = CLOTH_CONSUME; break;
                case (int)Commodity::Tools:  consumptionRate = TOOLS_DECAY; break;
                case (int)Commodity::Ale:    consumptionRate = ALE_CONSUME; break;
                case (int)Commodity::Timber: consumptionRate = TIMBER_CONSUME; break;
                default: consumptionRate = 0.005f; break;
            }

            float ownConsumption = village.population * consumptionRate;
            float surplus = village.goods[g] - ownConsumption * 2.0f;

            if (surplus > 0.0f) {
                float sellAmount = surplus * 0.5f;
                // Village gets money = quantity * market_price * 0.8 (transport cost)
                float revenue = sellAmount * market.prices[g] * 0.8f;

                village.goods[g] -= sellAmount;
                village.money += revenue;
                market.goods[g] += sellAmount;

                totalTradeVolume += sellAmount;
            }
        }

        // Record trade flow for visualization
        if (totalTradeVolume > 0.01f) {
            TradeFlow tf;
            tf.srcIdx = (int)vi;
            tf.dstIdx = nearestMarket;
            tf.volume = totalTradeVolume;
            tf.direction = 1.0f; // village -> market
            m_tradeFlows.push_back(tf);
        }
    }
}

// ── 3. Inter-Market Trade ──────────────────────────────────────────

void MedievalEconomy::interMarketTrade() {
    int n = (int)m_settlements.size();

    for (int si = 0; si < n; si++) {
        auto& source = m_settlements[si];
        if (source.type < 1) continue; // only market towns and above

        for (size_t ci = 0; ci < source.connections.size(); ci++) {
            int di = source.connections[ci];
            if (di <= si) continue; // process each pair once (lower index is source)
            if (di >= n) continue;

            auto& dest = m_settlements[di];
            if (dest.type < 1) continue; // destination must also be a market

            float distance = glm::length(source.pos - dest.pos);
            float roadQual = (ci < source.roadQuality.size()) ? source.roadQuality[ci] : 0.2f;
            float transportCost = distance / (roadQual + 0.1f) * 0.5f;
            float roadCapacity = 10.0f * (roadQual + 0.1f);

            float totalVolume = 0.0f;
            float netDirection = 0.0f; // positive = source->dest

            for (int g = 0; g < NUM_COMMODITIES; g++) {
                // Try source -> dest
                float priceDiffSD = dest.prices[g] - source.prices[g] - transportCost;
                if (priceDiffSD > 0.0f) {
                    float volume = std::min(source.goods[g] * 0.1f, roadCapacity);
                    if (volume > 0.01f) {
                        source.goods[g] -= volume;
                        dest.goods[g] += volume;
                        float profit = volume * priceDiffSD;
                        source.money += profit * 0.5f; // merchant profit to source
                        totalVolume += volume;
                        netDirection += volume;
                    }
                }
                // Try dest -> source
                float priceDiffDS = source.prices[g] - dest.prices[g] - transportCost;
                if (priceDiffDS > 0.0f) {
                    float volume = std::min(dest.goods[g] * 0.1f, roadCapacity);
                    if (volume > 0.01f) {
                        dest.goods[g] -= volume;
                        source.goods[g] += volume;
                        float profit = volume * priceDiffDS;
                        dest.money += profit * 0.5f;
                        totalVolume += volume;
                        netDirection -= volume;
                    }
                }
            }

            if (totalVolume > 0.01f) {
                TradeFlow tf;
                tf.srcIdx = si;
                tf.dstIdx = di;
                tf.volume = totalVolume;
                tf.direction = (netDirection >= 0.0f) ? 1.0f : -1.0f;
                m_tradeFlows.push_back(tf);
            }
        }
    }
}

// ── 4. Coastal/River Trade ─────────────────────────────────────────

void MedievalEconomy::coastalRiverTrade() {
    int n = (int)m_settlements.size();

    // Build list of port settlements
    std::vector<int> coastalPorts, riverPorts;
    for (int i = 0; i < n; i++) {
        if (m_settlements[i].isCoastalPort) coastalPorts.push_back(i);
        if (m_settlements[i].isRiverPort) riverPorts.push_back(i);
    }

    // Helper lambda for water trade between two settlements
    auto doWaterTrade = [&](int si, int di, float capacityMult, float costMult) {
        auto& source = m_settlements[si];
        auto& dest = m_settlements[di];
        float distance = glm::length(source.pos - dest.pos);
        float transportCost = distance * costMult * 0.5f;
        float capacity = 10.0f * capacityMult;

        float totalVolume = 0.0f;
        float netDirection = 0.0f;

        for (int g = 0; g < NUM_COMMODITIES; g++) {
            float priceDiffSD = dest.prices[g] - source.prices[g] - transportCost;
            if (priceDiffSD > 0.0f) {
                float volume = std::min(source.goods[g] * 0.1f, capacity);
                if (volume > 0.01f) {
                    source.goods[g] -= volume;
                    dest.goods[g] += volume;
                    float profit = volume * priceDiffSD;
                    source.money += profit * 0.5f;
                    totalVolume += volume;
                    netDirection += volume;
                }
            }
            float priceDiffDS = source.prices[g] - dest.prices[g] - transportCost;
            if (priceDiffDS > 0.0f) {
                float volume = std::min(dest.goods[g] * 0.1f, capacity);
                if (volume > 0.01f) {
                    dest.goods[g] -= volume;
                    source.goods[g] += volume;
                    float profit = volume * priceDiffDS;
                    dest.money += profit * 0.5f;
                    totalVolume += volume;
                    netDirection -= volume;
                }
            }
        }

        if (totalVolume > 0.01f) {
            TradeFlow tf;
            tf.srcIdx = si;
            tf.dstIdx = di;
            tf.volume = totalVolume;
            tf.direction = (netDirection >= 0.0f) ? 1.0f : -1.0f;
            m_tradeFlows.push_back(tf);
        }
    };

    // Coastal trade: between coastal ports (10x capacity, 0.2x cost)
    for (size_t i = 0; i < coastalPorts.size(); i++) {
        for (size_t j = i + 1; j < coastalPorts.size(); j++) {
            float dist = glm::length(m_settlements[coastalPorts[i]].pos -
                                     m_settlements[coastalPorts[j]].pos);
            // Only trade with ports within reasonable distance
            if (dist < 0.4f) {
                doWaterTrade(coastalPorts[i], coastalPorts[j], 10.0f, 0.2f);
            }
        }
    }

    // River trade: between river ports (3x capacity, 0.3x cost)
    for (size_t i = 0; i < riverPorts.size(); i++) {
        for (size_t j = i + 1; j < riverPorts.size(); j++) {
            float dist = glm::length(m_settlements[riverPorts[i]].pos -
                                     m_settlements[riverPorts[j]].pos);
            // Only trade with nearby river ports
            if (dist < 0.2f) {
                doWaterTrade(riverPorts[i], riverPorts[j], 3.0f, 0.3f);
            }
        }
    }
}

// ── 5. Full Consumption Model ──────────────────────────────────────

void MedievalEconomy::fullConsumption() {
    // Read average temperature for timber/fuel calculation
    // Use a simple seasonal estimate based on day of year
    float dayRad = 2.0f * 3.14159265f * (float)m_dayOfYear / 365.0f - 1.5707963f;
    float avgTemperature = 10.0f + 8.0f * std::sin(dayRad);

    for (auto& s : m_settlements) {
        float pop = (float)s.population;

        // ── Food consumption ──
        float wheatNeed  = pop * WHEAT_CONSUME;
        float barleyNeed = pop * BARLEY_CONSUME;
        float meatNeed   = pop * MEAT_CONSUME;
        float fishNeed   = pop * FISH_CONSUME;

        s.goods[(int)Commodity::Wheat]  -= std::min(s.goods[(int)Commodity::Wheat], wheatNeed);
        s.goods[(int)Commodity::Barley] -= std::min(s.goods[(int)Commodity::Barley], barleyNeed);
        s.goods[(int)Commodity::Meat]   -= std::min(s.goods[(int)Commodity::Meat], meatNeed);
        s.goods[(int)Commodity::Fish]   -= std::min(s.goods[(int)Commodity::Fish], fishNeed);

        // ── Clothing ──
        float clothNeed = pop * CLOTH_CONSUME;
        s.goods[(int)Commodity::Cloth] -= std::min(s.goods[(int)Commodity::Cloth], clothNeed);

        // ── Tool decay ──
        float toolDecay = pop * TOOLS_DECAY;
        s.goods[(int)Commodity::Tools] -= std::min(s.goods[(int)Commodity::Tools], toolDecay);

        // ── Ale (morale boost if available) ──
        float aleNeed = pop * ALE_CONSUME;
        float aleConsumed = std::min(s.goods[(int)Commodity::Ale], aleNeed);
        s.goods[(int)Commodity::Ale] -= aleConsumed;

        // ── Timber (fuel, higher in winter) ──
        float winterMult = std::max(1.0f, (5.0f - avgTemperature) / 5.0f);
        float timberNeed = pop * TIMBER_CONSUME * winterMult;
        s.goods[(int)Commodity::Timber] -= std::min(s.goods[(int)Commodity::Timber], timberNeed);
    }
}

// ── 6. Population Model Enhancement ───────────────────────────────

void MedievalEconomy::populationModel() {
    for (size_t si = 0; si < m_settlements.size(); si++) {
        auto& s = m_settlements[si];

        // Calculate food ratio
        float foodNeed = s.population * (WHEAT_CONSUME + BARLEY_CONSUME + MEAT_CONSUME + FISH_CONSUME);
        float foodAvail = s.goods[(int)Commodity::Wheat]
                        + s.goods[(int)Commodity::Barley]
                        + s.goods[(int)Commodity::Meat]
                        + s.goods[(int)Commodity::Fish];
        float foodRatio = (foodNeed > 0.001f) ? foodAvail / foodNeed : 1.0f;
        foodRatio = std::max(0.0f, std::min(5.0f, foodRatio)); // clamp sanity

        // Growth: if food_ratio > 1.2 AND money > 0
        if (foodRatio > 1.2f && s.money > 0.0f) {
            float growth = 0.0001f * s.population * (foodRatio - 1.0f);
            s.population += (int)growth;
        }

        // Decline: if food_ratio < 0.8
        if (foodRatio < 0.8f) {
            float decline = 0.0005f * s.population * (1.0f - foodRatio);
            s.population -= (int)std::max(1.0f, decline);
        }

        // Migration: 1% of population per month moves toward better food_ratio
        // (Run monthly, approximated as every 30 ticks)
        if (m_tick % 30 == 0) {
            // Find nearest connected settlement with better food ratio
            int bestNeighbor = -1;
            float bestRatio = foodRatio;

            for (int ci : s.connections) {
                if (ci < 0 || ci >= (int)m_settlements.size()) continue;
                auto& neighbor = m_settlements[ci];
                float nFoodNeed = neighbor.population * (WHEAT_CONSUME + BARLEY_CONSUME + MEAT_CONSUME + FISH_CONSUME);
                float nFoodAvail = neighbor.goods[(int)Commodity::Wheat]
                                 + neighbor.goods[(int)Commodity::Barley]
                                 + neighbor.goods[(int)Commodity::Meat]
                                 + neighbor.goods[(int)Commodity::Fish];
                float nRatio = (nFoodNeed > 0.001f) ? nFoodAvail / nFoodNeed : 1.0f;

                if (nRatio > bestRatio) {
                    bestRatio = nRatio;
                    bestNeighbor = ci;
                }
            }

            if (bestNeighbor >= 0 && bestRatio > foodRatio + 0.1f) {
                int migrants = std::max(1, (int)(s.population * 0.01f));
                migrants = std::min(migrants, s.population - 1); // keep at least 1
                s.population -= migrants;
                m_settlements[bestNeighbor].population += migrants;
            }
        }

        // Population caps by type
        int cap = POP_CAP_VILLAGE;
        if (s.type >= 2) cap = POP_CAP_CITY;
        else if (s.type >= 1) cap = POP_CAP_MARKET;

        s.population = std::max(1, std::min(s.population, cap));
    }
}

// ── Phase 3: Crafting ──────────────────────────────────────────────

void MedievalEconomy::craftGoods() {
    for (auto& s : m_settlements) {
        // Only market towns (1) and cities (2) craft
        if (s.type < 1) continue;

        float craftSkill = s.skills[1]; // crafting skill

        // ── Wool -> Cloth (weaving) ──
        {
            float woolAvail = s.goods[(int)Commodity::Wool];
            if (woolAvail > 0.01f) {
                float maxFromWool = woolAvail * 0.5f;
                float maxFromPop = s.population * 0.01f;
                float output = std::min(maxFromWool, maxFromPop) * craftSkill;
                output = std::max(0.0f, output);
                // Wool consumed = output / (0.5 * craftSkill) but capped to available
                float woolUsed = (craftSkill > 0.001f) ? output / (0.5f * craftSkill) : 0.0f;
                woolUsed = std::min(woolUsed, woolAvail);
                s.goods[(int)Commodity::Wool] -= woolUsed;
                s.goods[(int)Commodity::Cloth] += output;
            }
        }

        // ── Iron + Timber -> Tools (smithing) ──
        {
            float ironAvail = s.goods[(int)Commodity::Iron];
            float timberAvail = s.goods[(int)Commodity::Timber];
            float smithy = s.buildings[2]; // smithy building level

            if (ironAvail > 0.01f && timberAvail > 0.01f) {
                float ironCap = ironAvail * 0.3f;
                float timberCap = timberAvail * 0.2f;
                float output = std::min(ironCap, timberCap)
                             * craftSkill
                             * (0.5f + smithy * 0.5f);
                output = std::max(0.0f, output);
                // Consume proportional inputs
                float bottleneck = std::min(ironCap, timberCap);
                float denom = bottleneck * craftSkill * (0.5f + smithy * 0.5f);
                float scale = (denom > 0.001f) ? std::min(1.0f, output / denom) : 0.0f;
                float ironUsed = ironAvail * 0.3f * scale;
                float timberUsed = timberAvail * 0.2f * scale;
                s.goods[(int)Commodity::Iron] -= ironUsed;
                s.goods[(int)Commodity::Timber] -= timberUsed;
                s.goods[(int)Commodity::Tools] += output;
            }
        }

        // ── Barley -> Ale (brewing) ──
        {
            float barleyAvail = s.goods[(int)Commodity::Barley];
            if (barleyAvail > 0.01f) {
                float maxFromBarley = barleyAvail * 0.4f;
                float maxFromPop = s.population * 0.005f;
                float output = std::min(maxFromBarley, maxFromPop) * craftSkill;
                output = std::max(0.0f, output);
                float barleyUsed = (craftSkill > 0.001f) ? output / (0.4f * craftSkill) : 0.0f;
                barleyUsed = std::min(barleyUsed, barleyAvail);
                s.goods[(int)Commodity::Barley] -= barleyUsed;
                s.goods[(int)Commodity::Ale] += output;
            }
        }
    }
}

// ── Phase 3: Building Infrastructure ──────────────────────────────

void MedievalEconomy::buildInfrastructure() {
    for (auto& s : m_settlements) {
        // Only settlements with a lord or free towns (cities/market towns) build
        bool canBuild = (s.type >= 1) || (s.lord >= 0);
        if (!canBuild) continue;

        // Find the funder: if this settlement has a lord, the lord pays; else self-funded
        Settlement* funder = nullptr;
        if (s.lord >= 0 && s.lord < (int)m_settlements.size()) {
            funder = &m_settlements[s.lord];
        } else if (s.type >= 1) {
            funder = &s;
        }
        if (!funder) continue;

        // Build rate per tick when funded
        float buildRate = 0.001f;
        float stoneCost = 0.1f;   // stone per tick of construction
        float timberCost = 0.1f;  // timber per tick of construction
        float moneyCost = 0.5f;   // money per tick of construction

        // Prioritize buildings: church(0) -> mill(1) -> smithy(2) -> market_hall(3) -> walls(4)
        for (int b = 0; b < 5; b++) {
            if (s.buildings[b] >= 1.0f) continue; // already fully built

            // Check if funder has resources
            if (funder->money < moneyCost) break;
            if (funder->goods[(int)Commodity::Stone] < stoneCost) continue;
            if (funder->goods[(int)Commodity::Timber] < timberCost) continue;

            // Consume resources
            funder->money -= moneyCost;
            funder->goods[(int)Commodity::Stone] -= stoneCost;
            funder->goods[(int)Commodity::Timber] -= timberCost;

            // Increment building level
            s.buildings[b] = std::min(1.0f, s.buildings[b] + buildRate);

            // Apply building effects
            switch (b) {
                case 0: // Church: +culture, +health
                    s.culture = std::min(1.0f, s.culture + 0.0001f);
                    s.health = std::min(1.0f, s.health + 0.00005f);
                    break;
                case 1: // Mill: +farming_skill
                    s.skills[0] = std::min(1.0f, s.skills[0] + 0.00005f);
                    break;
                case 2: // Smithy: already affects tool production via formula
                    break;
                case 3: // Market_hall: +trading_skill
                    s.skills[2] = std::min(1.0f, s.skills[2] + 0.00005f);
                    break;
                case 4: // Walls: +military
                    s.skills[3] = std::min(1.0f, s.skills[3] + 0.00005f);
                    break;
            }

            // Only build one building per tick to distribute effort
            break;
        }
    }
}

// ── Phase 3: Lord Spending & Tax Collection ───────────────────────

void MedievalEconomy::lordSpending() {
    // Tax collection: lords collect from controlled settlements
    for (size_t i = 0; i < m_settlements.size(); i++) {
        auto& s = m_settlements[i];
        if (s.lord < 0 || s.lord >= (int)m_settlements.size()) continue;

        auto& lord = m_settlements[s.lord];

        // Calculate production value (sum of goods * prices)
        float productionValue = 0.0f;
        for (int g = 0; g < NUM_COMMODITIES; g++) {
            productionValue += s.goods[g] * s.prices[g];
        }

        // Set tax rate based on lord type
        if (lord.type == 2) {
            s.taxRate = 0.15f; // cities tax at 15%
        } else if (lord.type == 1) {
            s.taxRate = 0.10f; // market towns tax at 10%
        }

        float tax = productionValue * s.taxRate;
        // Take tax from settlement money (not goods directly)
        float actualTax = std::min(tax, s.money * 0.5f); // don't drain more than half
        s.money -= actualTax;
        lord.money += actualTax;
    }

    // Crown customs: 0.05 on inter-city trade (approximated as periodic drain on cities)
    for (auto& s : m_settlements) {
        if (s.type == 2) {
            float customs = s.money * 0.001f;
            s.money -= customs;
        }
    }

    // Lord spending priorities: food security > buildings > roads > military
    for (size_t si = 0; si < m_settlements.size(); si++) {
        auto& s = m_settlements[si];
        // Only lords spend (cities and market towns that are free / top of hierarchy)
        if (s.type < 1 || s.lord >= 0) continue; // only free lords

        // Food security: buy food if low
        float foodSupply = s.goods[(int)Commodity::Wheat]
                         + s.goods[(int)Commodity::Barley];
        float foodNeed = s.population * (WHEAT_CONSUME + BARLEY_CONSUME) * 30.0f; // 30 days reserve
        if (foodSupply < foodNeed && s.money > 10.0f) {
            float spend = std::min(s.money * 0.1f, 10.0f);
            s.money -= spend;
            s.goods[(int)Commodity::Wheat] += spend * 0.3f;
        }

        // Buildings: handled by buildInfrastructure() each tick

        // Roads: improve road quality to controlled settlements
        for (size_t c = 0; c < s.connections.size(); c++) {
            if (c >= s.roadQuality.size()) break;
            if (s.roadQuality[c] < 0.9f && s.money > 5.0f) {
                s.money -= 0.1f;
                s.roadQuality[c] = std::min(1.0f, s.roadQuality[c] + 0.0005f);
                // Also improve the other end's matching connection
                int other = s.connections[c];
                if (other >= 0 && other < (int)m_settlements.size()) {
                    for (size_t oc = 0; oc < m_settlements[other].connections.size(); oc++) {
                        if (m_settlements[other].connections[oc] == (int)si) {
                            if (oc < m_settlements[other].roadQuality.size()) {
                                m_settlements[other].roadQuality[oc] = s.roadQuality[c];
                            }
                            break;
                        }
                    }
                }
                break; // only one road per month
            }
        }
    }
}

// ── Phase 3: Settlement Upgrades ──────────────────────────────────

void MedievalEconomy::checkUpgrades() {
    // Ensure upgrade progress vector matches settlement count
    if (m_upgradeProgress.size() != m_settlements.size()) {
        m_upgradeProgress.resize(m_settlements.size(), 0);
    }

    for (size_t i = 0; i < m_settlements.size(); i++) {
        auto& s = m_settlements[i];
        if (s.type != 0) continue; // only villages can upgrade

        // Check conditions: population > 60, money > 100, has road to existing market
        bool hasMarketRoad = false;
        for (int ci : s.connections) {
            if (ci >= 0 && ci < (int)m_settlements.size() && m_settlements[ci].type >= 1) {
                hasMarketRoad = true;
                break;
            }
        }

        bool meetsConditions = (s.population > 60 && s.money > 100.0f && hasMarketRoad);

        if (meetsConditions) {
            m_upgradeProgress[i]++;
        } else {
            // Decay progress slowly if conditions not met
            m_upgradeProgress[i] = std::max(0, m_upgradeProgress[i] - 1);
        }

        // Upgrade after 100+ ticks of meeting conditions
        if (m_upgradeProgress[i] >= 100) {
            // Village -> Market Town
            s.type = 1;
            s.skills[2] = std::min(1.0f, s.skills[2] + 0.2f); // boost trading skill
            s.buildings[3] = std::max(s.buildings[3], 0.1f);    // start with small market hall
            m_upgradeProgress[i] = 0;

            // Nearby unattached villages should now attach to this new market town
            for (size_t j = 0; j < m_settlements.size(); j++) {
                if (m_settlements[j].type == 0 && m_settlements[j].lord < 0) {
                    float d = glm::length(s.pos - m_settlements[j].pos);
                    if (d < 0.08f) {
                        m_settlements[j].lord = (int)i;
                    }
                }
            }
        }
    }
}

// ── Interaction ─────────────────────────────────────────────────

void MedievalEconomy::onScroll(double, double yoff, bool, bool, bool) {
    // Zoom: adjust camera distance (2D-style zoom for Phase 1)
    m_camDist *= (yoff > 0) ? 0.9f : 1.1f;
    m_camDist = std::max(0.1f, std::min(5.0f, m_camDist));
}

void MedievalEconomy::onDrag(double dx, double dy) {
    // Pan: orbit camera (2D top-down panning in Phase 1)
    m_camOrbit += (float)dx * 0.3f;
    m_camTilt += (float)dy * 0.3f;
    m_camTilt = std::max(5.0f, std::min(89.0f, m_camTilt));
}

void MedievalEconomy::onKeyPress(int) {
    // No key controls in Phase 1
}

// ── Custom UI ───────────────────────────────────────────────────

void MedievalEconomy::drawCustomUI() {
    // Display mode dropdown
    int mode = (int)m_displayMode;
    if (ImGui::BeginCombo("View Layer", MED_DISPLAY_MODE_NAMES[mode])) {
        for (int i = 0; i < (int)MedDisplayMode::COUNT; i++) {
            if (ImGui::Selectable(MED_DISPLAY_MODE_NAMES[i], i == mode)) {
                m_displayMode = (MedDisplayMode)i;
            }
        }
        ImGui::EndCombo();
    }

    // Simulation controls
    if (ImGui::CollapsingHeader("Simulation", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Pre-seed progress
        if (m_preseeding) {
            float pct = (m_preseedTicks > 0)
                ? (float)m_preseedProgress / (float)m_preseedTicks
                : 0.0f;
            char buf[64];
            snprintf(buf, sizeof(buf), "Pre-seeding: %d/%d (%.0f%%)",
                     m_preseedProgress, m_preseedTicks, pct * 100);
            ImGui::ProgressBar(pct, ImVec2(-1, 0), buf);
            ImGui::Text("Year %d, Day %d", m_year, m_dayOfYear);
        } else {
            // Play / Pause / Step
            if (ImGui::Button(m_playing ? "Pause" : "Play")) {
                m_playing = !m_playing;
            }
            ImGui::SameLine();
            if (ImGui::Button("Step")) {
                advanceTick();
            }
            ImGui::SameLine();
            if (ImGui::Button("Pre-seed")) {
                m_preseedTicks = m_preseedYears * 365;
                m_preseeding = true;
                m_preseedProgress = 0;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Run %d years (%d ticks) without display to develop the economy.",
                                  m_preseedYears, m_preseedYears * 365);
            }

            // Speed slider
            ImGui::SliderInt("Ticks/Frame", &m_ticksPerFrame, 1, 100);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Each tick = 1 day. Higher = faster time progression.");
            }

            // Year counter
            ImGui::Text("Year %d, Day %d (Tick %d)", m_year, m_dayOfYear, m_tick);

            // Season indicator
            const char* seasons[] = {"Spring", "Summer", "Autumn", "Winter"};
            int season = (m_dayOfYear / 91) % 4; // approximate
            ImGui::SameLine();
            ImGui::Text(" [%s]", seasons[season]);
        }
    }

    // Settlement info
    if (ImGui::CollapsingHeader("Settlements", ImGuiTreeNodeFlags_DefaultOpen)) {
        int totalPop = 0;
        int counts[5] = {};
        for (const auto& s : m_settlements) {
            totalPop += s.population;
            if (s.type >= 0 && s.type < 5) counts[s.type]++;
        }

        ImGui::Text("Total: %d settlements, %d households (~%d people)",
                     (int)m_settlements.size(), totalPop, totalPop * 5);

        const char* typeNames[] = {"Villages", "Market Towns", "Cities", "Ports", "Mines"};
        for (int t = 0; t < 5; t++) {
            if (counts[t] > 0) {
                ImGui::Text("  %s: %d", typeNames[t], counts[t]);
            }
        }

        // Average food supply indicator
        if (!m_settlements.empty()) {
            float avgFood = 0.0f;
            for (const auto& s : m_settlements) {
                float food = s.goods[(int)Commodity::Wheat]
                           + s.goods[(int)Commodity::Barley] * 0.5f
                           + s.goods[(int)Commodity::Fish] * 1.5f
                           + s.goods[(int)Commodity::Meat] * 2.0f;
                float need = s.population * 0.1f;
                avgFood += (need > 0.001f) ? food / need : 1.0f;
            }
            avgFood /= m_settlements.size();
            ImGui::Text("Avg food supply: %.1f days", avgFood);
        }

        // Trade and wealth summary
        if (!m_settlements.empty()) {
            float totalMoney = 0.0f;
            float avgWheatPrice = 0.0f;
            int marketCount = 0;
            for (const auto& s : m_settlements) {
                totalMoney += s.money;
                if (s.type >= 1) {
                    avgWheatPrice += s.prices[(int)Commodity::Wheat];
                    marketCount++;
                }
            }
            if (marketCount > 0) avgWheatPrice /= marketCount;
            ImGui::Text("Total money: %.0f coins", totalMoney);
            ImGui::Text("Avg wheat price: %.2f (base: 1.0)", avgWheatPrice);
            ImGui::Text("Active trade routes: %d", (int)m_tradeFlows.size());
        }
    }

    // Terrain parameters in collapsible header
    if (ImGui::CollapsingHeader("Terrain Parameters")) {
        if (ImGui::Button("Regenerate")) {
            m_terrainDirty = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Rebuild terrain, place settlements, and reset simulation");
        }
    }

    // Error display
    if (!m_lastError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.3f, 0.3f, 1));
        ImGui::TextWrapped("Error: %s", m_lastError.c_str());
        ImGui::PopStyleColor();
    }
}

// ── Phase 4: Social Phase — knowledge spread + culture ─────────

void MedievalEconomy::socialPhase() {
    int n = (int)m_settlements.size();
    if (n == 0) return;

    // ── Knowledge/skill spread along trade routes ──
    // For each road connection with trade volume > 0,
    // transfer skill differences weighted by trade volume
    for (const auto& tf : m_tradeFlows) {
        if (tf.volume <= 0.0f) continue;
        if (tf.srcIdx < 0 || tf.srcIdx >= n) continue;
        if (tf.dstIdx < 0 || tf.dstIdx >= n) continue;

        auto& src = m_settlements[tf.srcIdx];
        auto& dst = m_settlements[tf.dstIdx];

        for (int s = 0; s < 4; s++) {
            float diff = dst.skills[s] - src.skills[s];
            float transfer = diff * tf.volume * 0.0005f;
            // Higher skill settlement teaches lower
            if (diff > 0.0f) {
                src.skills[s] += transfer * 0.3f;
            } else {
                dst.skills[s] -= transfer * 0.3f;
            }
            // Clamp skills to [0, 1]
            src.skills[s] = std::max(0.0f, std::min(1.0f, src.skills[s]));
            dst.skills[s] = std::max(0.0f, std::min(1.0f, dst.skills[s]));
        }
    }

    // ── Culture/literacy spread ──
    // Culture spreads from settlements with churches (buildings[0] > 0.3)
    for (int i = 0; i < n; i++) {
        auto& src = m_settlements[i];
        if (src.buildings[0] <= 0.3f) continue; // need church

        for (size_t c = 0; c < src.connections.size(); c++) {
            int di = src.connections[c];
            if (di < 0 || di >= n) continue;
            auto& dst = m_settlements[di];

            float cultureDiff = src.culture - dst.culture;
            if (cultureDiff > 0.0f) {
                dst.culture += cultureDiff * 0.001f * src.buildings[0];
                dst.culture = std::min(1.0f, dst.culture);
            }
        }
    }

    // ── Culture benefits: better tax compliance, less crime, more trade ──
    // Higher culture slightly boosts health recovery
    for (auto& s : m_settlements) {
        s.health += s.culture * 0.0001f;
        s.health = std::min(1.0f, s.health);
    }
}

// ── Phase 4: Disease Phase — plague system ─────────────────────

void MedievalEconomy::diseasePhase() {
    int n = (int)m_settlements.size();
    if (n == 0) return;

    for (int i = 0; i < n; i++) {
        auto& s = m_settlements[i];

        // Decrement immunity
        if (s.immunityTicks > 0) {
            s.immunityTicks--;
        }

        // Handle active disease
        if (s.diseaseActive) {
            s.diseaseTicks--;
            if (s.diseaseTicks <= 0) {
                // Disease ends — grant immunity
                s.diseaseActive = false;
                s.diseaseTicks = 0;
                s.immunityTicks = 1000;
                // Health slowly recovers
                s.health = std::min(1.0f, s.health + 0.05f);
            } else {
                // Ongoing disease: small daily population loss
                // (Main hit was at onset; this is ongoing attrition)
                float dailyLoss = 0.001f * (1.0f - s.health * 0.5f);
                int lost = (int)(s.population * dailyLoss);
                s.population = std::max(1, s.population - lost);

                // Spread to connected settlements
                for (size_t c = 0; c < s.connections.size(); c++) {
                    int di = s.connections[c];
                    if (di < 0 || di >= n) continue;
                    auto& dst = m_settlements[di];
                    if (dst.diseaseActive || dst.immunityTicks > 0) continue;

                    // Spread probability proportional to road quality
                    float roadQ = (c < s.roadQuality.size()) ? s.roadQuality[c] : 0.2f;
                    float spreadChance = roadQ * 0.005f;
                    // Simple deterministic pseudo-random based on tick + index
                    float rng = std::fmod(std::sin((float)(m_tick * 127 + i * 311 + di * 73)) * 43758.5453f, 1.0f);
                    rng = std::abs(rng);
                    if (rng < spreadChance) {
                        // Plague spreads!
                        float severity = 0.1f + 0.3f * std::abs(std::fmod(
                            std::sin((float)(m_tick * 53 + di * 97)) * 43758.5453f, 1.0f));
                        float actualSeverity = severity * (1.0f - dst.health * 0.5f);
                        int deaths = (int)(dst.population * actualSeverity);
                        dst.population = std::max(1, dst.population - deaths);
                        dst.diseaseActive = true;
                        dst.diseaseTicks = 30;
                        dst.health = std::max(0.0f, dst.health - 0.1f);
                    }
                }
            }
            continue;
        }

        // Check for new plague outbreak (only if not immune)
        if (s.immunityTicks > 0) continue;

        // plague_chance per year = population / 5000.0 * (1 - health) * trade_connections / 10.0
        // Convert to per-tick: divide by 365
        float tradeConnections = 0.0f;
        for (const auto& tf : m_tradeFlows) {
            if (tf.srcIdx == i || tf.dstIdx == i) {
                tradeConnections += 1.0f;
            }
        }
        float plagueChancePerYear = (float)s.population / 5000.0f
                                  * (1.0f - s.health)
                                  * tradeConnections / 10.0f;
        float plagueChancePerTick = plagueChancePerYear / 365.0f;

        // Deterministic pseudo-random check
        float rng = std::fmod(std::sin((float)(m_tick * 199 + i * 457)) * 43758.5453f, 1.0f);
        rng = std::abs(rng);
        if (rng < plagueChancePerTick && s.population > 200) {
            // Plague strikes!
            float severity = 0.1f + 0.3f * std::abs(std::fmod(
                std::sin((float)(m_tick * 67 + i * 131)) * 43758.5453f, 1.0f));
            float actualSeverity = severity * (1.0f - s.health * 0.5f);
            int deaths = (int)(s.population * actualSeverity);
            s.population = std::max(1, s.population - deaths);
            s.diseaseActive = true;
            s.diseaseTicks = 30;
            s.health = std::max(0.0f, s.health - 0.15f);
        }
    }
}

// ── Phase 4: Events System ─────────────────────────────────────

void MedievalEconomy::checkEvents() {
    int n = (int)m_settlements.size();
    if (n == 0) return;

    // ── Bad Harvest: every ~2500 ticks (7 years) ──
    // Reduce agriculture yield to 0.2x for 100 ticks in a random quadrant
    if (m_badHarvestTicks > 0) {
        m_badHarvestTicks--;
        // During bad harvest: reduce food production in affected quadrant
        for (auto& s : m_settlements) {
            bool inQuadrant = false;
            switch (m_badHarvestQuadrant) {
                case 0: inQuadrant = (s.pos.x < 0.5f && s.pos.y < 0.5f); break;
                case 1: inQuadrant = (s.pos.x >= 0.5f && s.pos.y < 0.5f); break;
                case 2: inQuadrant = (s.pos.x < 0.5f && s.pos.y >= 0.5f); break;
                case 3: inQuadrant = (s.pos.x >= 0.5f && s.pos.y >= 0.5f); break;
            }
            if (inQuadrant) {
                // Reduce wheat and barley production (applied as consumption of stored goods)
                s.goods[(int)Commodity::Wheat] *= 0.995f;
                s.goods[(int)Commodity::Barley] *= 0.995f;
            }
        }
        if (m_badHarvestTicks <= 0) {
            m_badHarvestQuadrant = -1;
        }
    } else if (m_tick > 0 && (m_tick - m_lastBadHarvestTick) > 2500) {
        // Check if bad harvest triggers
        float rng = std::abs(std::fmod(
            std::sin((float)(m_tick * 337)) * 43758.5453f, 1.0f));
        if (rng < 0.01f) { // ~1% chance per tick once cooldown passed
            m_badHarvestQuadrant = (int)(rng * 40.0f) % 4;
            m_badHarvestTicks = 100;
            m_lastBadHarvestTick = m_tick;
        }
    }

    // ── Innovation: every ~7000 ticks (20 years) ──
    // Pick a random high-culture settlement, boost one skill by 0.1, spread to neighbors
    if (m_tick > 0 && m_tick % 7000 == 0) {
        // Find settlement with highest culture
        int bestIdx = -1;
        float bestCulture = 0.0f;
        for (int i = 0; i < n; i++) {
            if (m_settlements[i].culture > bestCulture) {
                bestCulture = m_settlements[i].culture;
                bestIdx = i;
            }
        }
        if (bestIdx >= 0 && bestCulture > 0.2f) {
            // Pick a random skill to boost based on tick
            int skill = (m_tick / 7000) % 4;
            m_settlements[bestIdx].skills[skill] = std::min(1.0f,
                m_settlements[bestIdx].skills[skill] + 0.1f);
            // Spread to neighbors at half strength
            for (int ci : m_settlements[bestIdx].connections) {
                if (ci >= 0 && ci < n) {
                    m_settlements[ci].skills[skill] = std::min(1.0f,
                        m_settlements[ci].skills[skill] + 0.05f);
                }
            }
        }
    }

    // ── Market Charter: village -> market town upgrade ──
    // When village meets criteria: pop>60, money>100, road to market
    for (int i = 0; i < n; i++) {
        auto& s = m_settlements[i];
        if (s.type != 0) continue; // only villages

        if (s.population > 60 && s.money > 100.0f) {
            // Check if connected to a market
            bool hasMarketConnection = false;
            for (int ci : s.connections) {
                if (ci >= 0 && ci < n && m_settlements[ci].type >= 1) {
                    hasMarketConnection = true;
                    break;
                }
            }
            if (hasMarketConnection) {
                // Upgrade to market town
                s.type = 1;
                s.buildings[3] = std::max(s.buildings[3], 0.2f); // market hall
                s.skills[2] = std::max(s.skills[2], 0.3f); // trading skill
            }
        }
    }
}
