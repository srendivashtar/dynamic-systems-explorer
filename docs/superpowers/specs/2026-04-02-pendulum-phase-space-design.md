# Pendulum Phase Space Stability Explorer

## Overview

Replace the existing `DoublePendulum` system with `PendulumPhaseSpace` — a GPU-accelerated phase space stability map with interactive live simulation. The main viewport renders a 2D stability heatmap where each pixel represents one set of initial conditions, colored by a selectable stability measure. Users can press space bar over any point to launch a live CPU simulation in a side panel, accumulating multiple runs for comparison.

## System Architecture

### Class: `PendulumPhaseSpace`

Extends `DynamicSystem` with `usesGpu() = true`. Follows the same architecture as `ComplexFractal`:

- Owns a GLSL compute shader that runs RK4 double-pendulum integration per pixel
- Owns a `ColormapManager` for color mapping
- Manages a list of `LiveSim` instances for the side panel
- Reuses the axis-selector and modifier+scroll patterns from ComplexFractal

### Variables

Nine variables, any two selectable as axes:

| Index | ID | Label | Default | Range |
|-------|----|-------|---------|-------|
| 0 | `theta1` | θ₁ | 2.0 | [-π, π] |
| 1 | `theta2` | θ₂ | 2.5 | [-π, π] |
| 2 | `omega1` | ω₁ | 0.0 | [-10, 10] |
| 3 | `omega2` | ω₂ | 0.0 | [-10, 10] |
| 4 | `L1` | L₁ | 1.0 | [0.1, 3] |
| 5 | `L2` | L₂ | 1.0 | [0.1, 3] |
| 6 | `m1` | m₁ | 1.0 | [0.1, 10] |
| 7 | `m2` | m₂ | 1.0 | [0.1, 10] |
| 8 | `gravity` | g | 9.81 | [0.1, 20] |

Default axes: θ₁ (X) vs θ₂ (Y), range [-π, π] for both. Remaining variables become sliders (ω₁=ω₂=0 by default shows the classic "which starting angles are chaotic?" map).

### Additional Parameters (not axis-selectable)

- `max_steps`: integration steps per pixel (default 1000, range [100, 10000], logarithmic slider)
- `measure`: stability measure selector (combo box, see below)
- `dt`: integration timestep (default 0.01, range [0.001, 0.1])

## GPU Compute Shader

### RK4 Integrator (shared by all measures)

The shader embeds the double pendulum equations of motion. Each invocation:

1. Reads its pixel coordinate, maps to (axisX, axisY) values
2. Sets initial state: θ₁, θ₂, ω₁, ω₂ from variables (two overridden by axes)
3. Reads physical params: L₁, L₂, m₁, m₂, g from uniforms
4. Runs RK4 for `max_steps` iterations at timestep `dt`
5. Computes the selected stability measure
6. Maps measure to [0,1], samples colormap, writes pixel

The integrator uses `float` precision (not `double`) since phase space maps don't need deep-zoom precision and `float` is much faster on GPU for this kind of bulk integration.

### Equations of Motion

Standard double pendulum accelerations (same as existing `DoublePendulum::step`):

```
dθ = θ₁ - θ₂
M = m₁ + m₂
den₁ = M·L₁ - m₂·L₁·cos²(dθ)
den₂ = (L₂/L₁)·den₁

α₁ = (m₂·L₁·ω₁²·sin(dθ)·cos(dθ) + m₂·g·sin(θ₂)·cos(dθ) + m₂·L₂·ω₂²·sin(dθ) - M·g·sin(θ₁)) / den₁
α₂ = (-m₂·L₂·ω₂²·sin(dθ)·cos(dθ) + M·(g·sin(θ₁)·cos(dθ) - L₁·ω₁²·sin(dθ) - g·sin(θ₂))) / den₂
```

### Stability Measures

Selected by uniform `u_measure` (integer):

**0 — Flip Time**
Count integration steps until |θ₁| > π or |θ₂| > π. Output = steps / max_steps. Value of 1.0 means the pendulum never flipped within the integration window.

**1 — Lyapunov Exponent**
Run two copies of the integrator: one at (θ₁, θ₂, ω₁, ω₂) and one perturbed by ε=1e-5 in the θ₁ direction. Every 10 steps, compute the 4D distance between states, accumulate log(distance/ε), and renormalize the perturbed state back to distance ε from the primary. Final output = accumulated sum / (steps·dt). Map to colormap: negative (stable) maps to lower half, zero maps to center, positive (chaotic) maps to upper half.

**2 — Energy Variation**
Compute total energy E₀ = T + V at initial state. Track max|E(t) - E₀| / max(|E₀|, 1e-10) over all steps. Output = log10(variation) mapped to [0,1] over range [-10, 2]. This reveals numerical sensitivity — chaotic trajectories accumulate more integration error.

Energy formula:
```
T = 0.5·m₁·L₁²·ω₁² + 0.5·m₂·(L₁²·ω₁² + L₂²·ω₂² + 2·L₁·L₂·ω₁·ω₂·cos(θ₁-θ₂))
V = -(m₁+m₂)·g·L₁·cos(θ₁) - m₂·g·L₂·cos(θ₂)
```

**3 — Final Angular Velocity**
Integrate max_steps, output = (|ω₁| + |ω₂|) / normalization_factor. Normalization: clamp to [0, 20], divide by 20. Shows where kinetic energy concentrates.

**4 — Periodicity**
Track minimum 4D Euclidean distance from current state back to initial state (after the first 10% of steps, to skip the initial departure). Distance uses angle wrapping for θ₁, θ₂. Output = exp(-min_distance · 5), so near-periodic orbits → 1.0, divergent → 0.0.

## Live Simulation Side Panel

### Data Structure

```cpp
struct LiveSim {
    // Initial conditions
    double theta1_0, theta2_0, omega1_0, omega2_0;
    // Current state
    double theta1, theta2, omega1, omega2;
    // Physical params (copied at launch)
    double L1, L2, m1, m2, g;
    // Trajectory history
    std::vector<glm::dvec2> tipTrace;    // tip2 position for drawing
    std::vector<glm::dvec2> phaseTrace;  // (theta1, theta2) or whatever phase axes show
    // Display
    ImU32 color;
    bool active;
};
```

### Behavior

- **Space bar** while hovering viewport: map cursor pixel to (axisX, axisY) initial condition values. Create a new `LiveSim` with current slider values for non-axis params. Assign a color from a palette (8 distinct colors, cycling). Max 8 simultaneous sims — oldest removed if exceeded.
- **Backspace**: clear all live sims.
- Each frame, advance all active sims by `stepsPerFrame` RK4 steps (reuse the same equations as existing `DoublePendulum::step`, running on CPU).

### Side Panel Layout

Drawn in `drawCustomUI()` or a dedicated "Simulation" ImGui window:

**Top half — Physical pendulum animation:**
- Uses `ImGui::GetWindowDrawList()` to draw in a fixed-size region
- For each active sim: draw two line segments (origin→joint1→tip2) with circles at pivot, joint, and tip
- Draw tip trace as a polyline behind the pendulum
- Each sim in its assigned color

**Bottom half — Phase trajectory:**
- ImPlot plot showing trajectories
- X axis: θ₁ (or first axis variable), Y axis: θ₂ (or second axis variable)
- Each sim's phase trace as a colored line
- Auto-fit axes

### Cursor Position Indicator

When hovering the viewport, draw a small crosshair or dot on the phase space map showing where the next sim would be launched. This gives the user targeting feedback before pressing space.

## Modifier+Scroll Mapping

Same system as ComplexFractal. Non-axis, non-max_steps, non-measure slider params are mapped to modifier combos in order. For the default θ₁/θ₂ axes, this gives:

| Modifier | Param |
|----------|-------|
| None | Zoom |
| Ctrl | ω₁ |
| Shift | ω₂ |
| Alt | L₁ |
| Ctrl+Shift | L₂ |
| Ctrl+Alt | m₁ |
| Shift+Alt | m₂ |
| Ctrl+Shift+Alt | g |

## Colormap Additions

Add two diverging presets to the existing `ColormapManager`:

```
"Blue-White-Red":   {0,0,0.7}, {0.3,0.5,1}, {1,1,1}, {1,0.5,0.3}, {0.7,0,0}
"Green-White-Purple": {0,0.5,0.2}, {0.5,0.9,0.5}, {1,1,1}, {0.8,0.5,0.9}, {0.5,0,0.6}
```

These make Lyapunov exponent visualization more readable (stable=blue/green at center, chaotic=red/purple at extremes).

## Input Handling

- Scroll, drag, modifier+scroll: identical to ComplexFractal
- Space bar: launch live sim from cursor position (only when viewport hovered)
- Backspace: clear all live sims (only when viewport hovered)
- Key callbacks route through the existing GLFW callback chain

## Files to Create/Modify

### New Files
- `src/systems/pendulum_phase_space.h` — class declaration
- `src/systems/pendulum_phase_space.cpp` — implementation (GPU dispatch, live sim management, custom UI, shader generation)

### Modified Files
- `CMakeLists.txt` — add new source files
- `src/app.cpp` — replace `DoublePendulum` with `PendulumPhaseSpace` in system list, handle space/backspace keys
- `src/app.h` — add key state forwarding
- `src/main.cpp` — forward space/backspace key events to app
- `src/render/colormap.cpp` — add Blue-White-Red and Green-White-Purple presets

### Removed
- The `DoublePendulum` system is no longer added to the system list in `App::init()`. The source files (`double_pendulum.h/cpp`) can remain in the tree for reference but are unused.

## Testing

- Verify all 5 stability measures render distinct, meaningful patterns for the default θ₁ vs θ₂ configuration
- Verify axis switching works (e.g., θ₁ vs ω₁ produces a different map)
- Verify live sim launches from correct position and animates correctly
- Verify multiple simultaneous sims with distinct colors
- Verify backspace clears all sims
- Verify modifier+scroll adjusts correct params
- Verify diverging colormaps display correctly for Lyapunov measure
