#pragma once
#include "system.h"
#include "fractal_formula.h"
#include "../render/shader_compiler.h"
#include "../render/colormap.h"
#include <glad/gl.h>
#include <array>

struct FractalVarState {
    std::string id;
    std::string label;
    double value, min, max;
};

class ComplexFractal : public DynamicSystem {
public:
    ComplexFractal();
    ~ComplexFractal();

    const char* name() const override { return "Complex Fractal"; }
    std::vector<ParamDescriptor>& params() override { return m_sliderParams; }
    void setParam(const std::string& name, double value) override;
    void step(double) override {}
    void reset() override;

    bool usesGpu() const override { return true; }
    unsigned int getTexture() const override { return m_texture; }
    void dispatchCompute(int w, int h) override;

    void onScroll(double xoff, double yoff, bool ctrl, bool shift, bool alt) override;
    void onDrag(double dx, double dy) override;

    // Formula management
    void setFormula(int builtinIndex);
    void setCustomFormula(const std::string& expr);
    const FractalFormula& currentFormula() const { return m_formula; }
    const std::string& customExpr() const { return m_customExpr; }
    const std::string& lastError() const { return m_lastError; }

    // Axis configuration
    int axisX() const { return m_axisX; }
    int axisY() const { return m_axisY; }
    void setAxisX(int varIndex);
    void setAxisY(int varIndex);

    // Full variable list (for axis selector UI)
    const std::vector<FractalVarState>& allVars() const { return m_allVars; }

    // Programmatic control for screenshots
    void setCenter(double x, double y) { m_centerX = x; m_centerY = y; m_dirty = true; }
    void setZoom(double z) { m_zoom = z; m_dirty = true; }

    // Custom UI
    void drawCustomUI();

private:
    FractalFormula m_formula;
    std::string m_customExpr;
    std::string m_lastError;
    int m_currentBuiltin = 0;
    bool m_isCustom = false;

    // All variables: base 4 + formula extras
    std::vector<FractalVarState> m_allVars;

    // Slider params (only non-axis variables)
    std::vector<ParamDescriptor> m_sliderParams;

    int m_axisX = 2, m_axisY = 3;  // indices into m_allVars
    double m_centerX = 0.0, m_centerY = 0.0;
    double m_zoom = 1.0;
    int m_maxIter = 256;
    int m_baseIter = 256;
    bool m_autoIter = true;
    bool m_dirty = true;
    bool m_shaderDirty = true;

    GLuint m_computeProgram = 0;
    GLuint m_texture = 0;
    int m_texW = 0, m_texH = 0;

    ColormapManager m_colormap;
    bool m_colormapReady = false;
    float m_colorScale = 0.05f;
    float m_colorOffset = 0.0f;

    void rebuildVars();
    void rebuildSliders();
    void recompileShader();
    void ensureTexture(int w, int h);
    std::vector<std::string> varUniformNames() const;
};