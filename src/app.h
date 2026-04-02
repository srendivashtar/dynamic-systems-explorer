#pragma once
#include "systems/system.h"
#include "sim/integrator.h"
#include <vector>
#include <memory>

class App {
public:
    App();

    void init();
    void update();
    void renderUI();
    void handleScroll(double xoff, double yoff, bool ctrl, bool shift, bool alt);
    void handleMouseDrag(double dx, double dy);
    void handleKeyPress(int key);
    double viewportMouseX = 0, viewportMouseY = 0;
    void exportScreenshot(int w, int h);
    void exportCSV();

    int viewportWidth = 800;
    int viewportHeight = 600;
    bool viewportHovered = false;

private:
    std::vector<std::unique_ptr<DynamicSystem>> m_systems;
    int m_currentSystem = 0;
    SimState m_sim;

    // Panel visibility
    bool m_showSystems = true;
    bool m_showControls = true;
    bool m_showInfo = true;
    bool m_firstFrame = true;
    bool m_showSimPanel = true;

    void drawSystemPanel();
    void drawViewport();
    void drawControlBar();
    void drawInfoPanel();
    void drawSimulationPanel();
};