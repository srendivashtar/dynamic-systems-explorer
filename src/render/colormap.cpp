#include "colormap.h"
#include <cmath>
#include <algorithm>

ColormapManager::ColormapManager() {
    // ── Classic palettes ────────────────────────────────────
    m_maps.push_back({"HSV Rainbow", {
        {1,0,0}, {1,1,0}, {0,1,0}, {0,1,1}, {0,0,1}, {1,0,1}, {1,0,0}
    }});

    m_maps.push_back({"Ultra Fractal", {
        {0.0f, 0.027f, 0.392f},
        {0.125f, 0.420f, 0.796f},
        {0.929f, 1.0f, 1.0f},
        {1.0f, 0.667f, 0.0f},
        {0.0f, 0.008f, 0.0f},
        {0.0f, 0.027f, 0.392f}
    }});

    m_maps.push_back({"Inferno", {
        {0.001f, 0.0f, 0.014f},
        {0.282f, 0.141f, 0.458f},
        {0.866f, 0.317f, 0.226f},
        {0.993f, 0.906f, 0.144f},
        {0.988f, 0.998f, 0.645f}
    }});

    m_maps.push_back({"Viridis", {
        {0.267f, 0.004f, 0.329f},
        {0.283f, 0.141f, 0.458f},
        {0.127f, 0.566f, 0.551f},
        {0.369f, 0.789f, 0.383f},
        {0.993f, 0.906f, 0.144f}
    }});

    m_maps.push_back({"Magma", {
        {0.001f, 0.0f, 0.014f},
        {0.270f, 0.061f, 0.478f},
        {0.718f, 0.215f, 0.475f},
        {0.995f, 0.641f, 0.350f},
        {0.987f, 0.991f, 0.749f}
    }});

    m_maps.push_back({"Ocean", {
        {0.0f, 0.0f, 0.1f},
        {0.0f, 0.2f, 0.5f},
        {0.0f, 0.6f, 0.8f},
        {0.4f, 0.9f, 1.0f},
        {1.0f, 1.0f, 1.0f}
    }});

    m_maps.push_back({"Fire", {
        {0.0f, 0.0f, 0.0f},
        {0.3f, 0.0f, 0.0f},
        {0.8f, 0.2f, 0.0f},
        {1.0f, 0.6f, 0.0f},
        {1.0f, 1.0f, 0.4f},
        {1.0f, 1.0f, 1.0f}
    }});

    m_maps.push_back({"Ice", {
        {0.0f, 0.0f, 0.1f},
        {0.1f, 0.1f, 0.4f},
        {0.3f, 0.5f, 0.8f},
        {0.7f, 0.9f, 1.0f},
        {1.0f, 1.0f, 1.0f}
    }});

    m_maps.push_back({"Grayscale", {
        {0,0,0}, {1,1,1}
    }});

    m_maps.push_back({"Black-Blue-White", {
        {0,0,0}, {0,0,0.5f}, {0,0.3f,1}, {0.7f,0.9f,1}, {1,1,1}
    }});

    m_maps.push_back({"Neon", {
        {0.0f, 0.0f, 0.0f},
        {0.5f, 0.0f, 1.0f},
        {0.0f, 1.0f, 1.0f},
        {0.0f, 1.0f, 0.2f},
        {1.0f, 1.0f, 0.0f},
        {1.0f, 0.0f, 0.5f}
    }});

    m_maps.push_back({"Sunset", {
        {0.1f, 0.0f, 0.2f},
        {0.4f, 0.0f, 0.4f},
        {0.8f, 0.1f, 0.3f},
        {1.0f, 0.4f, 0.1f},
        {1.0f, 0.8f, 0.2f},
        {1.0f, 1.0f, 0.6f}
    }});

    m_maps.push_back({"Blue-White-Red", {
        {0.0f, 0.7f, 0.0f}, {0.3f, 0.5f, 1.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 0.5f, 0.3f}, {0.7f, 0.0f, 0.0f}
    }});

    m_maps.push_back({"Green-White-Purple", {
        {0.0f, 0.5f, 0.2f}, {0.5f, 0.9f, 0.5f}, {1.0f, 1.0f, 1.0f}, {0.8f, 0.5f, 0.9f}, {0.5f, 0.0f, 0.6f}
    }});
}

ColormapManager::~ColormapManager() {
    if (m_texture) glDeleteTextures(1, &m_texture);
}

void ColormapManager::init() {
    glGenTextures(1, &m_texture);
    uploadTexture(m_selected);
}

void ColormapManager::select(int idx) {
    if (idx < 0 || idx >= (int)m_maps.size()) return;
    m_selected = idx;
    uploadTexture(idx);
}

void ColormapManager::setInteriorColor(float r, float g, float b) {
    m_interior = {r, g, b};
}

std::vector<ColormapEntry> ColormapManager::interpolate(
    const std::vector<ColormapEntry>& stops, int size
) {
    std::vector<ColormapEntry> result(size);
    for (int i = 0; i < size; i++) {
        float t = (float)i / (float)(size - 1);
        float idx = t * (stops.size() - 1);
        int lo = (int)idx;
        int hi = std::min(lo + 1, (int)stops.size() - 1);
        float frac = idx - lo;

        result[i] = {
            stops[lo].r + frac * (stops[hi].r - stops[lo].r),
            stops[lo].g + frac * (stops[hi].g - stops[lo].g),
            stops[lo].b + frac * (stops[hi].b - stops[lo].b),
        };
    }
    return result;
}

void ColormapManager::uploadTexture(int idx) {
    auto lut = interpolate(m_maps[idx].stops, 256);

    // Pack into RGBA float array
    std::vector<float> data(256 * 4);
    for (int i = 0; i < 256; i++) {
        data[i*4+0] = lut[i].r;
        data[i*4+1] = lut[i].g;
        data[i*4+2] = lut[i].b;
        data[i*4+3] = 1.0f;
    }

    glBindTexture(GL_TEXTURE_1D, m_texture);
    glTexImage1D(GL_TEXTURE_1D, 0, GL_RGBA32F, 256, 0, GL_RGBA, GL_FLOAT, data.data());
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_WRAP_S, GL_REPEAT);
}