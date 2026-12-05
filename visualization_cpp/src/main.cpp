#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_opengl3_loader.h"
#include "implot.h"
#include <GLFW/glfw3.h>

#include "core/TelemetryStore.hpp"
#include "net/SimTelemetryGenerator.hpp"
#include "net/WsTelemetryClient.hpp"
#include "ui/DashboardLayout.hpp"
#include "ui/Theme.hpp"

#include <cstdio>

#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <windows.h>

namespace {
void ApplyWindowsDarkFrame(GLFWwindow* window) {
  HWND hwnd = glfwGetWin32Window(window);
  if (!hwnd) return;
  HMODULE dwm = LoadLibraryA("dwmapi.dll");
  if (!dwm) return;
  using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
  auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(
      GetProcAddress(dwm, "DwmSetWindowAttribute"));
  if (fn) {
    const BOOL dark_mode = TRUE;
    fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark_mode, sizeof(dark_mode));
    const COLORREF border_color = RGB(130, 178, 255);
    fn(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border_color, sizeof(border_color));
  }
  FreeLibrary(dwm);
}
}  // namespace
#endif

static void GlfwErrorCallback(int error, const char* description) {
  std::fprintf(stderr, "GLFW Error %d: %s\n", error, description);
}

int main() {
  glfwSetErrorCallback(GlfwErrorCallback);
  if (!glfwInit()) {
    return 1;
  }

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

  GLFWwindow* window = glfwCreateWindow(1440, 860, "SHERIFF // GCS (C++)", nullptr, nullptr);
  if (!window) {
    glfwTerminate();
    return 1;
  }

  glfwMakeContextCurrent(window);
  glfwSwapInterval(1);

#ifdef _WIN32
  ApplyWindowsDarkFrame(window);
#endif

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImPlot::CreateContext();

  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;

  sheriff::ui::ApplyNavyGlassTheme();

  ImGui_ImplGlfw_InitForOpenGL(window, true);
  ImGui_ImplOpenGL3_Init("#version 330");

  sheriff::core::TelemetryStore store(900);
  sheriff::net::SimTelemetryGenerator sim_gen(store);
  sheriff::net::WsTelemetryClient ws_client(store);

  store.SetCommandCallback([&](const std::string& json_payload) {
    if (store.GetActiveSource() == sheriff::core::TelemetrySource::Sim) {
      sim_gen.HandleCommandJson(json_payload);
    } else {
      ws_client.SendJson(json_payload);
    }
  });

  sim_gen.Start();

  sheriff::ui::DashboardLayout dashboard(store, ws_client);

  while (!glfwWindowShouldClose(window)) {
    glfwPollEvents();

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    dashboard.Render();

    ImGui::Render();
    int display_w = 0;
    int display_h = 0;
    glfwGetFramebufferSize(window, &display_w, &display_h);
    glViewport(0, 0, display_w, display_h);
    glClearColor(
        sheriff::ui::Palette::kCanvasBg.x,
        sheriff::ui::Palette::kCanvasBg.y,
        sheriff::ui::Palette::kCanvasBg.z,
        1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
      GLFWwindow* backup_current_context = glfwGetCurrentContext();
      ImGui::UpdatePlatformWindows();
      ImGui::RenderPlatformWindowsDefault();
      glfwMakeContextCurrent(backup_current_context);
    }

    glfwSwapBuffers(window);
  }

  ws_client.Disconnect();
  sim_gen.Stop();

  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImPlot::DestroyContext();
  ImGui::DestroyContext();

  glfwDestroyWindow(window);
  glfwTerminate();
  return 0;
}