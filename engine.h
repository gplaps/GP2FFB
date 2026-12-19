#pragma once

// Background loop which reads the game and talks to the wheel
// Used by both the settings window and the console display

// === Windows & DirectInput ===
#include <windows.h>

// === Standard Includes ===
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

// === Project Includes ===
#include "settings.h"

// === Shared Telemetry Display Data ===
struct TelemetryDisplayData {
    //GP2
    
    double gp2_structSize = 0.0;
    
    double gp2_isInRace = 0.0;
    double gp2_isPlayer = 0.0;
    double gp2_isPaused = 0.0;
    double gp2_isReplay = 0.0;
    double gp2_isX86MenuOn = 0.0;
    int gp2_deviceID = 0;

    double gp2_speedKmh = 0.0;
    double gp2_stWheelAngle = 0.0;
    double gp2_tyreTurnAngle = 0.0;
    double gp2_slipAngleFront = 0.0;
    double gp2_slipAngleRear = 0.0;

    float gp2_magLat_lf = 0.0;
    float gp2_magLat_rf = 0.0;

    float gp2_magLong_lf = 0.0;
    float gp2_magLong_rf = 0.0;

    double gp2_surfaceType_lf = 0.0;
    double gp2_surfaceType_rf = 0.0;
    double gp2_surfaceType_lr = 0.0;
    double gp2_surfaceType_rr = 0.0;

    double gp2_rideHeights_lf = 0.0;
    double gp2_rideHeights_rf = 0.0;
    double gp2_rideHeights_lr = 0.0;
    double gp2_rideHeights_rr = 0.0;

    double gp2_wheelSpin_13C_lf = 0.0;
    double gp2_wheelSpin_13C_rf = 0.0;
    double gp2_wheelSpin_13C_lr = 0.0;
    double gp2_wheelSpin_13C_rr = 0.0;

    double gp2_notOnDamper_lf = 0.0;
    double gp2_notOnDamper_rf = 0.0;
    double gp2_notOnDamper_lr = 0.0;
    double gp2_notOnDamper_rr = 0.0;

    double gp2_calc_248_lf = 0.0;
    double gp2_calc_248_rf = 0.0;
    double gp2_calc_248_lr = 0.0;
    double gp2_calc_248_rr = 0.0;

    double gp2_wheel_2AC_lf = 0.0;
    double gp2_wheel_2AC_rf = 0.0;
    double gp2_wheel_2AC_lr = 0.0;
    double gp2_wheel_2AC_rr = 0.0;


    

    // Vehicle Dynamics calculated data
    double vd_lateralG = 0.0;
    double vd_frontLeftForce_N = 0.0;
    double vd_frontRightForce_N = 0.0;
    double vd_frontLeftLong_N = 0.0;
    double vd_frontRightLong_N = 0.0;
    double vd_frontLeftRealLong_N = 0.0;
    double vd_frontRightRealLong_N = 0.0;
    int vd_directionVal = 0;
    //double vd_yaw = 0.0;
    double vd_slip = 0.0;
    int vd_forceMagnitude = 0;

    // Individual tire forces
    double vd_force_lf = 0.0;
    double vd_force_rf = 0.0;
    double vd_force_lr = 0.0;
    double vd_force_rr = 0.0;

    // Aggregate forces
    double vd_frontLateralForce = 0.0;
    double vd_rearLateralForce = 0.0;
    double vd_totalLateralForce = 0.0;
    double vd_yawMoment = 0.0;
};

// === Shared Globals ===
extern std::mutex displayMutex;
extern TelemetryDisplayData displayData;
extern int g_currentFFBForce;
extern int g_currentFrontLoad;
extern std::atomic<bool> enableTelemetryDisplay;
extern std::atomic<bool> enableLogFile;

// === Engine Status ===
// This is what the settings window shows

enum class DeviceState {
    Connecting,
    None, // no wheel selected
    Connected,
    NotFound, // not plugged in, keeps looking for it
    Busy, // not responding or another program has it
    Error
};

enum class GameState {
    Waiting, // x86GP2 isn't running
    WrongVersion,
    Menu,
    Paused, // paused, or the x86GP2 menu is open
    Replay,
    OtherCar, // watching someone else
    Driving
};

const int numAxes = 8; // X, Y, Z, Rx, Ry, Rz, Slider 1, Slider 2

struct EngineStatus {
    // Wheel
    DeviceState deviceState = DeviceState::Connecting;
    std::wstring deviceName;
    std::wstring deviceMessage;
    bool deviceHasFFB = false;

    // Game
    GameState gameState = GameState::Waiting;
    double physicsHz = 0.0; // how often the game updates

    // Force feedback
    bool ffbEnabled = true; // Start/Stop button
    bool constantRunning = false;
    bool vibrationRunning = false;
    bool damperRunning = false;
    bool springRunning = false;
    int ffbForce = 0; // -10000 to 10000

    // Telemetry
    double speedKmh = 0.0;
    double steeringDeg = 0.0;
    double tireLatLF = 0.0;
    double tireLatRF = 0.0;
    double tireLongLF = 0.0;
    double tireLongRF = 0.0;
    int surfaceLF = 0; // 0 asphalt, 1 low kerb, 2 high kerb, 3 grass, 4 gravel
    int surfaceRF = 0;

    // Wheel inputs (axes are 0.0 to 1.0)
    bool inputValid = false;
    bool axisPresent[numAxes] = {};
    std::wstring axisName[numAxes];
    double axisValue[numAxes] = {};
    int buttonCount = 0;
    unsigned char buttons[128] = {};

    uint64_t frame = 0;
};

// === Engine Functions ===

// Start the loop, DirectInput needs a window to attach to
void Engine_Start(HWND coopWindow, const FFBSettings& settings);

// Stop all forces and let go of the wheel
void Engine_Shutdown();

// Send new settings, these apply on the next frame
void Engine_UpdateSettings(const FFBSettings& settings);

// Start/Stop button
void Engine_SetFFBEnabled(bool enabled);

// Look for the wheel again
void Engine_ReconnectDevice();

EngineStatus Engine_GetStatus();

// Wait until we know if the wheel was found or not
DeviceState Engine_WaitForDevice(DWORD timeoutMs);
