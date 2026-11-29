// Engine360 Xbox 360 entry (origin: Fortnite360 engine/xbox360/xbox_main.cpp, made generic). xsdk's start-up calls
// main(); this starts the async log and a 5-second watchdog (default.log shows where a hang stopped), runs the game
// through e360::run, then hands the console back to the dashboard.
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <time.h>
#include <vector>
#include "xsdk/log.h"

namespace e360 { int run(int argc, char** argv); }
extern "C" void xenonStatus(char* out, int size);
extern "C" void xenonTraceDump();
extern "C" void xenonAudioReport();
extern volatile uint32_t g_xDraws, g_xFrames;
extern "C" void xenonLogStart();
extern "C" void xenonDrainGpu();
extern "C" void xenonAssignThread(uint32_t, const char*);
extern "C" [[noreturn]] void xenonExitToDashboard();

// Backend switches read by d3d9.cpp / platform.cpp. Developer overrides come from game:\launch_args.txt.
bool g_xDetailedTrace = false;   // --gputrace: fence every few draws to find GPU hangs
bool g_xSceneCheck = false;      // diagnostic captures use the scene-check file names
bool g_xLegacySync = false;      // --safesync: wait for the GPU every frame (slow, safest)
bool g_xGpuCapture = false;      // --gpucapture: write frame-12 PPM captures to game:\ (diagnostics)
std::atomic<bool> g_xSameCore{false};  // --samecore: keep every worker on hardware thread 0

int main(int, char**) {
    xenonLogStart();
    xenonAssignThread(0, "game/render");
    xsdk_log_write("Engine360: starting");
    std::atomic<bool> watchdogStop{false};
    std::thread watchdog([&] {
        uint32_t lastDraws = 0, still = 0;
        for (int t = 5;; t += 5) {
            for (int part = 0; part < 25 && !watchdogStop.load(); ++part) {
                timespec d{0, 200000000};
                nanosleep(&d, nullptr);
            }
            if (watchdogStop.load()) return;
            char line[400];
            xenonStatus(line, sizeof line);
            xsdk_log_write("watchdog %d s: %s", t, line);
            xenonAudioReport();
            still = g_xDraws && g_xDraws == lastDraws ? still + 1 : 0;  // drawing started, then 10 s without a draw
            lastDraws = g_xDraws;
            if (still == 2) xenonTraceDump();
        }
    });
    std::vector<std::string> args = {"default.xex"};
    if (FILE* f = fopen("game:\\launch_args.txt", "rb")) {  // optional developer arguments; never ship this file
        char token[256];
        unsigned parsed = 0;
        while (parsed++ < 32 && fscanf(f, "%255s", token) == 1) {
            std::string a = token;
            if (a == "--gputrace") g_xDetailedTrace = true;
            else if (a == "--gpucapture") g_xGpuCapture = true;
            else if (a == "--safesync") g_xLegacySync = true;
            else if (a == "--samecore") g_xSameCore = true;
            else args.push_back(a);
        }
        fclose(f);
        xsdk_log_write("launch_args.txt: %u arguments", unsigned(args.size() - 1));
    }
    std::vector<char*> argv;
    for (std::string& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    int r = e360::run(int(args.size()), argv.data());
    watchdogStop = true;
    if (watchdog.joinable()) watchdog.join();
    xenonDrainGpu();
    xsdk_log_write("Engine360: exit %d", r);
    xenonExitToDashboard();  // ends outstanding workers without running joinable global thread destructors
}
