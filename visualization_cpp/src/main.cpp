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
WNDPROC s_prev_wndproc = nullptr;

LRESULT CALLBACK CustomFramelessWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  switch (msg) {
    case WM_GETMINMAXINFO: {
      // Ensure maximizing respects the Windows taskbar work area
      HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
      if (monitor) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(monitor, &mi)) {
          auto* mmi = reinterpret_cast<MINMAXINFO*>(lparam);
          mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
          mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
          mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
          mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
          return 0;
        }
      }
      break;
    }
    case WM_NCHITTEST: {
      // Allow native edge/corner resizing on the frameless window
      if (!IsZoomed(hwnd)) {
        RECT rc{};
        GetWindowRect(hwnd, &rc);
        const int x = static_cast<int>(static_cast<short>(LOWORD(lparam)));
        const int y = static_cast<int>(static_cast<short>(HIWORD(lparam)));
        constexpr int kBorder = 6;
        const bool left   = (x >= rc.left && x < rc.left + kBorder);
        const bool right  = (x <= rc.right && x > rc.right - kBorder);
        const bool top    = (y >= rc.top && y < rc.top + kBorder);
        const bool bottom = (y <= rc.bottom && y > rc.bottom - kBorder);

        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
      }
      break;
    }
    default:
      break;
  }
  return CallWindowProcW(s_prev_wndproc, hwnd, msg, wparam, lparam);
}

void ApplyWindowsFramelessStyle(GLFWwindow* window) {
  HWND hwnd = glfwGetWin32Window(window);
  if (!hwnd) return;

  s_prev_wndproc = reinterpret_cast<WNDPROC>(
      SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(CustomFramelessWndProc)));

  HMODULE dwm = LoadLibraryA("dwmapi.dll");
  if (!dwm) return;
  using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
  auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(
      GetProcAddress(dwm, "DwmSetWindowAttribute"));
  if (fn) {
    const BOOL dark_mode = TRUE;
    fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark_mode, sizeof(dark_mode));
    const DWORD corner_pref = 2 /* DWMWCP_ROUND */;
    fn(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner_pref, sizeof(corner_pref));
    const COLORREF border_color = RGB(52, 58, 68);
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
  glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
#ifdef __APPLE__
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

  GLFWwindow* window = glfwCreateWindow(1480, 880, "SHERIFF // GCS (C++)", nullptr, nullptr);
  if (!window) {
    glfwTerminate();
    return 1;
  }

  glfwMakeContextCurrent(window);
  glfwSwapInterval(1);

#ifdef _WIN32
  ApplyWindowsFramelessStyle(window);
#endif

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImPlot::CreateContext();

  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;  // Prevent creating imgui.ini on every run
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

  sheriff::ui::DashboardLayout dashboard(window, store, ws_client);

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