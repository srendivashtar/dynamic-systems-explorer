#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <implot.h>
#include <iostream>

#include "app.h"
#include "profiling/profiling.h"
#include "profiling/gpu_timer.h"

// Mouse state for drag handling
static double lastMouseX = 0, lastMouseY = 0;
static bool dragging = false;
static App* g_app = nullptr;

// Input callbacks are set up as lambdas in main()

int main() {
    if (!glfwInit()) {
        std::cerr << "GLFW init failed\n";
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

    GLFWwindow* win = glfwCreateWindow(1400, 900, "Dynamic Systems Explorer", nullptr, nullptr);
    if (!win) {
        std::cerr << "Window creation failed\n";
        glfwTerminate();
        return 1;
    }

    glfwMakeContextCurrent(win);
    glfwSwapInterval(1); // vsync

    int version = gladLoadGL(glfwGetProcAddress);
    if (!version) {
        std::cerr << "glad failed to load GL\n";
        return 1;
    }
    std::cout << "OpenGL " << GLAD_VERSION_MAJOR(version) << "." << GLAD_VERSION_MINOR(version) << "\n";

    // Init profiling
    PROFILE_GPU_CONTEXT();
    GPU_TIMER_INIT();
    NSIGHT_NAME_THREAD("Main Thread");

    // Setup ImGui
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGui::StyleColorsDark();

    ImGui_ImplGlfw_InitForOpenGL(win, false); // false: we manage callbacks ourselves
    ImGui_ImplOpenGL3_Init("#version 430");

    // Enable docking
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    // Setup callbacks — chain to ImGui so UI widgets receive input
    glfwSetScrollCallback(win, [](GLFWwindow* w, double xoff, double yoff) {
        ImGui_ImplGlfw_ScrollCallback(w, xoff, yoff);
        if (g_app && g_app->viewportHovered) {
            bool ctrl  = glfwGetKey(w, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
                         glfwGetKey(w, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
            bool shift = glfwGetKey(w, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                         glfwGetKey(w, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
            bool alt   = glfwGetKey(w, GLFW_KEY_LEFT_ALT) == GLFW_PRESS ||
                         glfwGetKey(w, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;
            g_app->handleScroll(xoff, yoff, ctrl, shift, alt);
        }
    });
    glfwSetMouseButtonCallback(win, [](GLFWwindow* w, int button, int action, int mods) {
        ImGui_ImplGlfw_MouseButtonCallback(w, button, action, mods);
        if (button == GLFW_MOUSE_BUTTON_LEFT) {
            if (action == GLFW_PRESS && g_app && g_app->viewportHovered) {
                dragging = true;
                glfwGetCursorPos(w, &lastMouseX, &lastMouseY);
            } else if (action == GLFW_RELEASE) {
                dragging = false;
            }
        }
    });
    glfwSetCursorPosCallback(win, [](GLFWwindow* w, double x, double y) {
        ImGui_ImplGlfw_CursorPosCallback(w, x, y);
        if (dragging && g_app) {
            g_app->handleMouseDrag(x - lastMouseX, y - lastMouseY);
            lastMouseX = x; lastMouseY = y;
        }
    });
    glfwSetKeyCallback(win, [](GLFWwindow* w, int key, int scancode, int action, int mods) {
        ImGui_ImplGlfw_KeyCallback(w, key, scancode, action, mods);
        if (action == GLFW_PRESS && g_app && g_app->viewportHovered) {
            g_app->handleKeyPress(key);
        }
    });
    glfwSetCharCallback(win, ImGui_ImplGlfw_CharCallback);

    // Init app
    App app;
    g_app = &app;
    app.init();

    // Main loop
    while (!glfwWindowShouldClose(win)) {
        PROFILE_FRAME();
        NSIGHT_MARK("Frame");

        {
            PROF_SCOPE("PollEvents");
            glfwPollEvents();
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        // Create dockspace over entire window
        ImGuiID dockspaceId = ImGui::GetID("MainDockSpace");
        ImGui::DockSpaceOverViewport(dockspaceId, nullptr);

        {
            PROF_SCOPE("App::update");
            app.update();
        }
        {
            PROF_SCOPE("App::renderUI");
            app.renderUI();
        }

        {
            PROF_SCOPE("ImGui::Render");
            ImGui::Render();
        }

        int fbW, fbH;
        glfwGetFramebufferSize(win, &fbW, &fbH);
        glViewport(0, 0, fbW, fbH);
        glClearColor(0.1f, 0.1f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        {
            PROF_SCOPE("ImGui::RenderDrawData");
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }

        {
            PROF_SCOPE("SwapBuffers");
            glfwSwapBuffers(win);
        }

        PROFILE_GPU_COLLECT();
        GPU_TIMER_COLLECT();
    }

    // Cleanup
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}