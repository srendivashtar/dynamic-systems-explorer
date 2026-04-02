#pragma once
#include <string>
#include <vector>
#include <glm/glm.hpp>

struct ParamDescriptor {
    std::string name;
    double min, max, defaultVal, value;
};

class DynamicSystem {
public:
    virtual ~DynamicSystem() = default;
    virtual const char* name() const = 0;
    virtual std::vector<ParamDescriptor>& params() = 0;
    virtual void setParam(const std::string& name, double value) = 0;
    virtual void step(double dt) = 0;
    virtual void reset() = 0;
    virtual const std::vector<glm::dvec2>& trajectory() const {
        static std::vector<glm::dvec2> empty; return empty;
    }
    virtual size_t maxTrajectoryLength() const { return 10000; }
    virtual bool usesGpu() const { return false; }
    virtual unsigned int getTexture() const { return 0; }
    virtual void dispatchCompute(int, int) {}
    virtual void onScroll(double, double, bool ctrl, bool shift, bool alt) {}
    virtual void onDrag(double, double) {}
    virtual void onKeyPress(int key) {}
};