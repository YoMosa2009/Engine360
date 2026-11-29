// Engine360 Xbox Series X|S entry: a UWP CoreApplication (C++/WinRT) for Xbox Developer Mode. It hands its CoreWindow
// to the Direct3D 11 backend, pumps CoreWindow events for e360::run, maps Windows.Gaming.Input gamepads to the XInput
// calls the engine core makes, and gives the core its install (data) and LocalState (log) folders.
// Build: engine/platform/xbox_series/CMakeLists.txt (Visual Studio + Windows SDK). Status: see docs/XBOX_SERIES.md.
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Graphics.Display.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>
#include <windows.h>
#include <xinput.h>
#include <mutex>
#include <string>
#include <vector>

using namespace winrt;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::Gaming::Input;
using namespace winrt::Windows::UI::Core;

extern "C" void* g_e360CoreWindow = nullptr;  // read by engine/platform/d3d11/d3d11.cpp
namespace e360 {
int run(int argc, char** argv);
void uwpKeyEvent(int vk, bool down);
}

namespace {
CoreWindow g_window{nullptr};
bool g_closing = false;
std::mutex g_padLock;
std::vector<Gamepad> g_pads;

std::string narrow(const hstring& w) { return to_string(w); }
}  // namespace

namespace e360 {
bool uwpPumpEvents() {
    if (g_window) g_window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
    return !g_closing;
}
void uwpWindowSize(int& w, int& h) {
    if (!g_window) return;
    auto bounds = g_window.Bounds();
    float scale = 1.0f;
    try {
        scale = float(winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView().RawPixelsPerViewPixel());
    } catch (...) {
    }
    w = int(bounds.Width * scale + 0.5f), h = int(bounds.Height * scale + 0.5f);
}
std::string uwpInstallDir() { return narrow(winrt::Windows::ApplicationModel::Package::Current().InstalledLocation().Path()); }
std::string uwpLocalDir() { return narrow(winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path()); }
}  // namespace e360

// The engine core calls XInput; on Xbox the supported UWP controller API is Windows.Gaming.Input.
extern "C" DWORD WINAPI XInputGetState(DWORD user, XINPUT_STATE* state) {
    *state = XINPUT_STATE{};
    Gamepad pad{nullptr};
    {
        std::lock_guard<std::mutex> lock(g_padLock);
        if (user < g_pads.size()) pad = g_pads[user];
    }
    if (!pad) return ERROR_DEVICE_NOT_CONNECTED;
    GamepadReading r = pad.GetCurrentReading();
    auto b = r.Buttons;
    auto has = [&](GamepadButtons x) { return (b & x) == x; };
    WORD w = 0;
    if (has(GamepadButtons::DPadUp)) w |= XINPUT_GAMEPAD_DPAD_UP;
    if (has(GamepadButtons::DPadDown)) w |= XINPUT_GAMEPAD_DPAD_DOWN;
    if (has(GamepadButtons::DPadLeft)) w |= XINPUT_GAMEPAD_DPAD_LEFT;
    if (has(GamepadButtons::DPadRight)) w |= XINPUT_GAMEPAD_DPAD_RIGHT;
    if (has(GamepadButtons::Menu)) w |= XINPUT_GAMEPAD_START;
    if (has(GamepadButtons::View)) w |= XINPUT_GAMEPAD_BACK;
    if (has(GamepadButtons::LeftThumbstick)) w |= XINPUT_GAMEPAD_LEFT_THUMB;
    if (has(GamepadButtons::RightThumbstick)) w |= XINPUT_GAMEPAD_RIGHT_THUMB;
    if (has(GamepadButtons::LeftShoulder)) w |= XINPUT_GAMEPAD_LEFT_SHOULDER;
    if (has(GamepadButtons::RightShoulder)) w |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
    if (has(GamepadButtons::A)) w |= XINPUT_GAMEPAD_A;
    if (has(GamepadButtons::B)) w |= XINPUT_GAMEPAD_B;
    if (has(GamepadButtons::X)) w |= XINPUT_GAMEPAD_X;
    if (has(GamepadButtons::Y)) w |= XINPUT_GAMEPAD_Y;
    auto axis = [](double v) { return SHORT(v >= 1 ? 32767 : v <= -1 ? -32767 : v * 32767); };
    state->Gamepad.wButtons = w;
    state->Gamepad.bLeftTrigger = BYTE(r.LeftTrigger * 255), state->Gamepad.bRightTrigger = BYTE(r.RightTrigger * 255);
    state->Gamepad.sThumbLX = axis(r.LeftThumbstickX), state->Gamepad.sThumbLY = axis(r.LeftThumbstickY);
    state->Gamepad.sThumbRX = axis(r.RightThumbstickX), state->Gamepad.sThumbRY = axis(r.RightThumbstickY);
    state->dwPacketNumber = DWORD(r.Timestamp);
    return ERROR_SUCCESS;
}
extern "C" DWORD WINAPI XInputSetState(DWORD user, XINPUT_VIBRATION* v) {
    Gamepad pad{nullptr};
    {
        std::lock_guard<std::mutex> lock(g_padLock);
        if (user < g_pads.size()) pad = g_pads[user];
    }
    if (!pad) return ERROR_DEVICE_NOT_CONNECTED;
    GamepadVibration vib{};
    vib.LeftMotor = v ? v->wLeftMotorSpeed / 65535.0 : 0, vib.RightMotor = v ? v->wRightMotorSpeed / 65535.0 : 0;
    pad.Vibration(vib);
    return ERROR_SUCCESS;
}

struct App : implements<App, IFrameworkViewSource, IFrameworkView> {
    IFrameworkView CreateView() { return *this; }
    void Initialize(CoreApplicationView const&) {
        Gamepad::GamepadAdded([](auto&&, Gamepad const& pad) {
            std::lock_guard<std::mutex> lock(g_padLock);
            g_pads.push_back(pad);
        });
        Gamepad::GamepadRemoved([](auto&&, Gamepad const& pad) {
            std::lock_guard<std::mutex> lock(g_padLock);
            for (size_t i = 0; i < g_pads.size(); i++)
                if (g_pads[i] == pad) { g_pads.erase(g_pads.begin() + i); break; }
        });
    }
    void Load(hstring const&) {}
    void Uninitialize() {}
    void SetWindow(CoreWindow const& window) {
        g_window = window;
        g_e360CoreWindow = winrt::get_abi(window);
        window.Closed([](auto&&, auto&&) { g_closing = true; });
        window.KeyDown([](auto&&, KeyEventArgs const& a) { e360::uwpKeyEvent(int(a.VirtualKey()), true); });
        window.KeyUp([](auto&&, KeyEventArgs const& a) { e360::uwpKeyEvent(int(a.VirtualKey()), false); });
        // B on Xbox navigates "back" by default; games handle it themselves.
        winrt::Windows::UI::Core::SystemNavigationManager::GetForCurrentView().BackRequested(
            [](auto&&, BackRequestedEventArgs const& a) { a.Handled(true); });
    }
    void Run() {
        g_window.Activate();
        char name[] = "game";
        char* argv[] = {name, nullptr};
        e360::run(1, argv);
        CoreApplication::Exit();
    }
};

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    winrt::init_apartment();
    CoreApplication::Run(make<App>());
    return 0;
}
