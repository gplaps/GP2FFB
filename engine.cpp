// Background loop which reads the game and talks to the wheel
// This used to be ProcessLoop in main.cpp

/*
 * Copyright 2026 gplaps
 *
 * Licensed under the MIT License (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     https://opensource.org/licenses/MIT
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 */

// === Standard Library Includes ===
#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <thread>

// === Windows & DirectInput ===
#include <windows.h>
#include <mmsystem.h>
#include <dinput.h>

// === Project Includes ===
#include "engine.h"
#include "ffb_setup.h"
#include "telemetry_reader.h"
#include "calculations/vehicle_dynamics.h"
#include "forces/constant_force.h"
#include "forces/periodic_force.h"
#include "forces/damper_effect.h"
#include "forces/spring_effect.h"

#ifdef _MSC_VER
#pragma comment(lib, "winmm.lib") // for timeBeginPeriod
#endif

// === Shared Globals ===
std::mutex displayMutex;
TelemetryDisplayData displayData;
int g_currentFFBForce = 0;
int g_currentFrontLoad = 0;
std::atomic<bool> enableTelemetryDisplay{ false };
std::atomic<bool> enableLogFile{ false };

// I think this is how we tell it these things are DirectInput stuff?
IDirectInputEffect* constantForceEffect = nullptr;
IDirectInputEffect* periodicVibrationEffect = nullptr;
IDirectInputEffect* damperEffect = nullptr;
IDirectInputEffect* springEffect = nullptr;

#define FFB_INTERVAL 16.67 // ~60 FPS FFB
#define FADE_IN_TIME 500.0 // ms to bring the forces back after a pause
#define STALE_TIME 500 // ms without new data before we let go of the wheel
#define GP2_STRUCT_SIZE 2720 // x86GP2 version check

// === Thread Stuff ===
static std::thread g_thread;
static std::atomic<bool> g_quit{ false };
static std::atomic<bool> g_running{ false };
static HWND g_coopWindow = nullptr;

// Requests from the settings window
static std::mutex g_pendingMutex;
static FFBSettings g_pendingSettings;
static bool g_hasPending = false;
static std::atomic<bool> g_ffbEnabled{ true };
static std::atomic<bool> g_reconnectDevice{ false };

// Status for the settings window
static std::mutex g_statusMutex;
static EngineStatus g_status;

// === Global Force Feedback Flags & States ===
// Only the loop uses these
static FFBSettings g_active;
static bool g_haveActive = false;

static bool enableRateLimit = false;
static bool enableConstantForce = false;
static bool enableWeightForce = false;
static bool enableVibrationForce = false;
static bool enableDamperEffect = false;
static bool enableSpringEffect = false;

static bool constantStarted = false;
static bool damperStarted = false;
static bool springStarted = false;

static DIJOYSTATE2 js;

static DeviceState deviceState = DeviceState::Connecting;
static std::wstring deviceMessage;
static std::wstring deviceProductName;
static bool deviceHasFFB = false;
static int deviceButtonCount = 0;
static bool axisPresent[numAxes] = {};
static std::wstring axisName[numAxes];
static LONG axisMin[numAxes] = {};
static LONG axisMax[numAxes] = {};
static int deviceFailFrames = 0;
static double nextDeviceRetry = 0.0;
static double nextEffectRetry = 0.0;
static bool lastInputValid = false;

static double nextGameAttempt = 0.0;
static bool firstReadingVD = true;
static bool versionOK = false;
static bool versionWarned = false;
static double fadeIn = 0.0; // 0.0 to 1.0

static LARGE_INTEGER qpcFreq, qpcStart;

static double NowMs() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - qpcStart.QuadPart) * 1000.0 / (double)qpcFreq.QuadPart;
}

static std::wstring Hex(HRESULT hr) {
    std::wstringstream ss;
    ss << L"0x" << std::hex << std::uppercase << (unsigned long)hr;
    return ss.str();
}

static bool IsTrue(const std::wstring& v) {
    return v == L"true" || v == L"True";
}

const DWORD axisOffsets[numAxes] = {
    DIJOFS_X, DIJOFS_Y, DIJOFS_Z, DIJOFS_RX, DIJOFS_RY, DIJOFS_RZ, DIJOFS_SLIDER(0), DIJOFS_SLIDER(1)
};
static const wchar_t* axisDefaultNames[numAxes] = {
    L"X axis", L"Y axis", L"Z axis", L"X rotation", L"Y rotation", L"Z rotation", L"Slider 1", L"Slider 2"
};


// === Force Effect Creators ===
void CreateConstantForceEffect(LPDIRECTINPUTDEVICE8 device) {
    if (!device) return;

    DICONSTANTFORCE cf = { 0 };

    DIEFFECT eff = {};
    eff.dwSize = sizeof(DIEFFECT);
    eff.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    eff.dwDuration = INFINITE;
    eff.dwGain = 10000;
    eff.dwTriggerButton = DIEB_NOTRIGGER;
    eff.cAxes = 1;
    DWORD axes[1] = { DIJOFS_X };
    LONG dir[1] = { 0 };
    eff.rgdwAxes = axes;
    eff.rglDirection = dir;
    eff.cbTypeSpecificParams = sizeof(DICONSTANTFORCE);
    eff.lpvTypeSpecificParams = &cf;

    DIPROPRANGE diprg = {};
    diprg.diph.dwSize = sizeof(DIPROPRANGE);
    diprg.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    diprg.diph.dwHow = DIPH_BYOFFSET;
    diprg.diph.dwObj = DIJOFS_X;
    diprg.lMin = -10000;
    diprg.lMax = 10000;
    matchedDevice->SetProperty(DIPROP_RANGE, &diprg.diph);

    HRESULT hr = device->CreateEffect(GUID_ConstantForce, &eff, &constantForceEffect, nullptr);
    if (FAILED(hr)) {
        constantForceEffect = nullptr;
        LogMessage(L"[ERROR] Failed to create constant force effect. HRESULT: " + Hex(hr));
    }
    else {
        LogMessage(L"[INFO] Initial constant force created");
    }
}

void CreateDamperEffect(IDirectInputDevice8* device) {
    if (!device) return;

    DICONDITION condition = {};
    condition.lOffset = 0;
    condition.lPositiveCoefficient = 8000;
    condition.lNegativeCoefficient = 8000;
    condition.dwPositiveSaturation = 10000;
    condition.dwNegativeSaturation = 10000;
    condition.lDeadBand = 0;

    DIEFFECT eff = {};
    eff.dwSize = sizeof(DIEFFECT);
    eff.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    eff.dwDuration = INFINITE;
    eff.dwGain = 10000;
    eff.dwTriggerButton = DIEB_NOTRIGGER;
    eff.cAxes = 1;
    DWORD axes[1] = { DIJOFS_X };
    LONG dir[1] = { 0 };
    eff.rgdwAxes = axes;
    eff.rglDirection = dir;
    eff.cbTypeSpecificParams = sizeof(DICONDITION);
    eff.lpvTypeSpecificParams = &condition;

    HRESULT hr = device->CreateEffect(GUID_Damper, &eff, &damperEffect, nullptr);
    if (FAILED(hr) || !damperEffect) {
        damperEffect = nullptr;
        LogMessage(L"[ERROR] Failed to create damper effect. HRESULT: " + Hex(hr));
    }
    else {
        LogMessage(L"[INFO] Initial damper effect created");
    }
}

void CreateSpringEffect(IDirectInputDevice8* device) {
    if (!device) return;

    DICONDITION condition = {};
    condition.lOffset = 0;
    condition.lPositiveCoefficient = 8000;
    condition.lNegativeCoefficient = 8000;
    condition.dwPositiveSaturation = 10000;
    condition.dwNegativeSaturation = 10000;
    condition.lDeadBand = 0;

    DIEFFECT eff = {};
    eff.dwSize = sizeof(DIEFFECT);
    eff.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    eff.dwDuration = INFINITE;
    eff.dwGain = 10000;
    eff.dwTriggerButton = DIEB_NOTRIGGER;
    eff.cAxes = 1;
    DWORD axes[1] = { DIJOFS_X };
    LONG dir[1] = { 0 };
    eff.rgdwAxes = axes;
    eff.rglDirection = dir;
    eff.cbTypeSpecificParams = sizeof(DICONDITION);
    eff.lpvTypeSpecificParams = &condition;

    HRESULT hr = device->CreateEffect(GUID_Spring, &eff, &springEffect, nullptr);
    if (FAILED(hr) || !springEffect) {
        springEffect = nullptr;
        LogMessage(L"[ERROR] Failed to create spring effect. HRESULT: " + Hex(hr));
    }
    else {
        LogMessage(L"[INFO] Initial spring effect created");
    }
}

// === Start & Stop Effects ===


// Set constant force to zero so we don't resume with an old force
static void ZeroConstantForce() {
    if (!constantForceEffect) return;
    DICONSTANTFORCE cf = { 0 };
    DIEFFECT eff = {};
    eff.dwSize = sizeof(DIEFFECT);
    eff.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    eff.cAxes = 1;
    DWORD axes[1] = { DIJOFS_X };
    LONG dir[1] = { 0 };
    eff.rgdwAxes = axes;
    eff.rglDirection = dir;
    eff.cbTypeSpecificParams = sizeof(DICONSTANTFORCE);
    eff.lpvTypeSpecificParams = &cf;
    constantForceEffect->SetParameters(&eff, DIEP_TYPESPECIFICPARAMS);
    g_currentFFBForce = 0;
}

// Start or stop an effect if needed
static void SyncEffect(IDirectInputEffect* effect, bool& started, bool want, const wchar_t* name) {
    if (!effect) {
        started = false;
        return;
    }
    if (want && !started) {
        if (effect == constantForceEffect) ZeroConstantForce();
        HRESULT hr = effect->Start(1, 0);
        if (SUCCEEDED(hr)) {
            started = true;
            LogMessage(std::wstring(L"[INFO] ") + name + L" started");
        }
    }
    else if (!want && started) {
        if (effect == constantForceEffect) ZeroConstantForce();
        effect->Stop();
        started = false;
        LogMessage(std::wstring(L"[INFO] ") + name + L" stopped");
    }
}

static void StopAllEffects() {
    SyncEffect(constantForceEffect, constantStarted, false, L"Constant force");
    SyncEffect(damperEffect, damperStarted, false, L"Damper effect");
    SyncEffect(springEffect, springStarted, false, L"Spring effect");
    StopPeriodicVibrationEffect(periodicVibrationEffect);
    g_currentFFBForce = 0;
}

static void ReleaseEffects() {
    StopAllEffects();
    if (constantForceEffect) { constantForceEffect->Release(); constantForceEffect = nullptr; }
    if (periodicVibrationEffect) { periodicVibrationEffect->Release(); periodicVibrationEffect = nullptr; }
    if (damperEffect) { damperEffect->Release(); damperEffect = nullptr; }
    if (springEffect) { springEffect->Release(); springEffect = nullptr; }
}

static void CreateMissingEffects() {
    if (!matchedDevice || !deviceHasFFB) return;
    if (!constantForceEffect) CreateConstantForceEffect(matchedDevice);
    if (!periodicVibrationEffect) CreatePeriodicVibrationEffect(matchedDevice, &periodicVibrationEffect);
    if (!damperEffect) CreateDamperEffect(matchedDevice);
    if (!springEffect) CreateSpringEffect(matchedDevice);
}

// === Wheel Setup ===

static void CloseDevice() {
    ReleaseEffects();
    if (matchedDevice) {
        matchedDevice->Unacquire();
        matchedDevice->Release();
        matchedDevice = nullptr;
    }
    deviceHasFFB = false;
    deviceButtonCount = 0;
    lastInputValid = false;
    for (int i = 0; i < numAxes; ++i) {
        axisPresent[i] = false;
        axisName[i].clear();
    }
}

static void SetDeviceState(DeviceState s, const std::wstring& msg) {
    deviceState = s;
    deviceMessage = msg;
}

// Open the wheel from the settings
// verbose is off when we keep checking if it's plugged in, otherwise it fills the log
static bool OpenDevice(bool verbose) {
    CloseDevice();
    deviceProductName.clear();

    if (TrimCopy(targetDeviceName).empty()) {
        SetDeviceState(DeviceState::None, L"No wheel selected");
        return false;
    }

    if (!InitializeDevice(verbose)) {
        if (verbose) {
            LogMessage(L"[ERROR] Failed to initialize DirectInput or find device: " + targetDeviceName);
            ListAvailableDevices();
        }
        SetDeviceState(DeviceState::NotFound, L"Not found - is it plugged in?");
        return false;
    }

    // ONLY configure device if it was found successfully
    HRESULT hr = matchedDevice->SetDataFormat(&c_dfDIJoystick2);
    if (FAILED(hr)) {
        LogMessage(L"[ERROR] Failed to set data format: " + Hex(hr));
        CloseDevice();
        SetDeviceState(DeviceState::Error, L"Failed to set data format (" + Hex(hr) + L")");
        return false;
    }

    hr = matchedDevice->SetCooperativeLevel(g_coopWindow, DISCL_BACKGROUND | DISCL_EXCLUSIVE);
    if (FAILED(hr)) {
        LogMessage(L"[ERROR] Failed to set cooperative level: " + Hex(hr));
        LogMessage(L"[ERROR] Another application may be using the device exclusively");
        CloseDevice();
        SetDeviceState(DeviceState::Error, L"Could not take control of the wheel (" + Hex(hr) + L")");
        return false;
    }

    // Check the name, buttons and if it has FFB
    DIDEVICEINSTANCE inst = {};
    inst.dwSize = sizeof(inst);
    if (SUCCEEDED(matchedDevice->GetDeviceInfo(&inst))) deviceProductName = inst.tszProductName;

    DIDEVCAPS caps = {};
    caps.dwSize = sizeof(caps);
    if (SUCCEEDED(matchedDevice->GetCapabilities(&caps))) {
        deviceHasFFB = (caps.dwFlags & DIDC_FORCEFEEDBACK) != 0;
        deviceButtonCount = (int)(std::min<DWORD>)(caps.dwButtons, 128);
    }

    // Get the name and range of each axis
    for (int i = 0; i < numAxes; ++i) {
        DIDEVICEOBJECTINSTANCE oi = {};
        oi.dwSize = sizeof(oi);
        if (FAILED(matchedDevice->GetObjectInfo(&oi, axisOffsets[i], DIPH_BYOFFSET))) continue;
        axisPresent[i] = true;
        axisName[i] = oi.tszName[0] ? oi.tszName : axisDefaultNames[i];

        DIPROPRANGE r = {};
        r.diph.dwSize = sizeof(DIPROPRANGE);
        r.diph.dwHeaderSize = sizeof(DIPROPHEADER);
        r.diph.dwHow = DIPH_BYOFFSET;
        r.diph.dwObj = axisOffsets[i];
        if (SUCCEEDED(matchedDevice->GetProperty(DIPROP_RANGE, &r.diph)) && r.lMax > r.lMin) {
            axisMin[i] = r.lMin;
            axisMax[i] = r.lMax;
        }
        else {
            axisMin[i] = 0;
            axisMax[i] = 65535;
        }
    }

    hr = matchedDevice->Acquire();
    if (FAILED(hr)) {
        LogMessage(L"[WARNING] Initial acquire failed: " + Hex(hr) + L" (this is often normal)");
    }
    else {
        LogMessage(L"[INFO] Device acquired successfully");
    }

    // Create all effects now so they can be turned on and off while driving
    if (deviceHasFFB) {
        CreateMissingEffects();
    }
    else {
        LogMessage(L"[WARNING] " + deviceProductName + L" does not report force feedback support");
    }

    // Creating the constant force changes the X axis range so read it again
    if (axisPresent[0]) {
        DIPROPRANGE r = {};
        r.diph.dwSize = sizeof(DIPROPRANGE);
        r.diph.dwHeaderSize = sizeof(DIPROPHEADER);
        r.diph.dwHow = DIPH_BYOFFSET;
        r.diph.dwObj = DIJOFS_X;
        if (SUCCEEDED(matchedDevice->GetProperty(DIPROP_RANGE, &r.diph)) && r.lMax > r.lMin) {
            axisMin[0] = r.lMin;
            axisMax[0] = r.lMax;
        }
    }

    deviceFailFrames = 0;
    LogMessage(L"[INFO] Device found and initialized successfully");
    SetDeviceState(DeviceState::Connected, deviceHasFFB ? L"Connected" : L"Connected (no force feedback support)");
    return true;
}

// Read the wheel inputs
static bool PollDevice(double now) {
    if (!matchedDevice) return false;

    bool reacquired = false;
    if (FAILED(matchedDevice->Poll())) {
        if (SUCCEEDED(matchedDevice->Acquire())) reacquired = true;
        matchedDevice->Poll();
    }

    HRESULT hr = matchedDevice->GetDeviceState(sizeof(DIJOYSTATE2), &js);
    if (SUCCEEDED(hr)) {
        if (reacquired || deviceFailFrames > 0) {
            // Effects are gone when the wheel was lost, start them again
            constantStarted = damperStarted = springStarted = false;
            ResetPeriodicVibrationState();
            if (deviceFailFrames > 0) LogMessage(L"[INFO] Wheel is responding again");
        }
        deviceFailFrames = 0;
        if (deviceState != DeviceState::Connected) {
            SetDeviceState(DeviceState::Connected, deviceHasFFB ? L"Connected" : L"Connected (no force feedback support)");
        }
        return true;
    }

    deviceFailFrames++;
    if (deviceFailFrames == 1) {
        LogMessage(L"[WARNING] Wheel not responding: " + Hex(hr));
    }
    if (hr == DIERR_OTHERAPPHASPRIO) {
        SetDeviceState(DeviceState::Busy, L"In use by another program (exclusive)");
    }
    else {
        SetDeviceState(DeviceState::Busy, L"Not responding (" + Hex(hr) + L")");
    }

    // Check if it was unplugged every ~3 seconds
    if (deviceFailFrames % 180 == 0 && directInput) {
        if (directInput->GetDeviceStatus(matchedDeviceGuid) != DI_OK) {
            LogMessage(L"[WARNING] Wheel was unplugged");
            CloseDevice();
            SetDeviceState(DeviceState::NotFound, L"Unplugged - waiting for it to come back");
            nextDeviceRetry = now + 3000.0;
        }
    }
    return false;
}

// === Settings ===

// Use new settings from the window
static void ApplySettings(const FFBSettings& s) {
    bool first = !g_haveActive;
    bool deviceChanged = first || s.device != g_active.device;

    if (!first) {
        // Log what changed
        if (s.mode != g_active.mode) {
            LogMessage(L"[INFO] Force mode set to " + GetForceModeLabel(s.mode));
            fadeIn = 0.0;
        }
        if (s.force != g_active.force) LogMessage(L"[INFO] Force set to " + std::to_wstring(s.force) + L"%");
        if (s.invert != g_active.invert) LogMessage(std::wstring(L"[INFO] Invert ") + (s.invert ? L"on" : L"off"));
        if (s.limit != g_active.limit) LogMessage(std::wstring(L"[INFO] Rate limit ") + (s.limit ? L"on" : L"off"));
    }

    g_active = s;
    g_haveActive = true;
    SettingsToLegacyGlobals(s);

    // Parse FFB effect toggles from config <- should all ffb types be enabled? Allows user to select if they dont like damper for instance
    enableRateLimit = IsTrue(targetLimitEnabled);
    enableConstantForce = IsTrue(targetConstantEnabled);
    enableWeightForce = IsTrue(targetWeightEnabled);
    enableDamperEffect = IsTrue(targetDamperEnabled);
    enableSpringEffect = IsTrue(targetSpringEnabled);
    enableVibrationForce = IsTrue(targetVibrationEnabled);
    enableTelemetryDisplay = IsTrue(targetTelemetryEnabled);
    enableLogFile = IsTrue(targetLogEnabled);

    if (deviceChanged) {
        if (!first) LogMessage(L"[INFO] Switching wheel to: " + s.device);
        OpenDevice(true);
        nextDeviceRetry = NowMs() + 3000.0;
    }
}

static void TakePendingRequests(double now) {
    FFBSettings s;
    bool have = false;
    {
        std::lock_guard<std::mutex> lock(g_pendingMutex);
        if (g_hasPending) {
            s = g_pendingSettings;
            g_hasPending = false;
            have = true;
        }
    }
    if (have) ApplySettings(s);

    if (g_reconnectDevice.exchange(false)) {
        LogMessage(L"[INFO] Reconnecting wheel...");
        OpenDevice(true);
        nextDeviceRetry = now + 3000.0;
    }
}

static double ParseScale(const std::wstring& v, double fallback) {
    try {
        return std::stod(v);
    }
    catch (...) {
        return fallback;
    }
}

// === Game State ===

static GameState GetGameState(const RawTelemetry& t) {
    if (!t.gp2_isInRace) return GameState::Menu;
    if (t.gp2_isReplay) return GameState::Replay;
    if (t.gp2_isPaused || t.gp2_isX86MenuOn) return GameState::Paused;
    if (!t.gp2_isPlayer) return GameState::OtherCar;
    return GameState::Driving;
}

// Check if the game sent something new since the last frame
static bool IsNewData(const RawTelemetry& a, const RawTelemetry& b) {
    return a.gp2_speedKmh != b.gp2_speedKmh || a.gp2_stWheelAngle != b.gp2_stWheelAngle ||
        a.gp2_magLat_lf != b.gp2_magLat_lf || a.gp2_magLat_rf != b.gp2_magLat_rf ||
        a.gp2_wheelSpin_13C_lf != b.gp2_wheelSpin_13C_lf || a.gp2_wheelSpin_13C_rf != b.gp2_wheelSpin_13C_rf ||
        a.gp2_wheelSpin_13C_lr != b.gp2_wheelSpin_13C_lr || a.gp2_wheelSpin_13C_rr != b.gp2_wheelSpin_13C_rr;
}

// Make sure this is the right version of x86GP2
static bool IsKnownVersion(const RawTelemetry& t) {
    if (versionOK) return true;
    int size = static_cast<int>(t.gp2_structSize);
    if (size == GP2_STRUCT_SIZE) {
        LogMessage(L"[INFO] x86GP2 version check passed - struct size: " + std::to_wstring(size));
        versionOK = true;
        return true;
    }
    if (size != 0 && !versionWarned) { // 0 = the game is still starting up
        LogMessage(L"[ERROR] This is the wrong version of x86GP2, please update and try again.");
        LogMessage(L"[ERROR] Expected struct size: " + std::to_wstring(GP2_STRUCT_SIZE) + L", Got: " + std::to_wstring(size));
        versionWarned = true;
    }
    return false;
}

// === Main Loop ===
// Loop which kicks stuff off and coordinates everything!
static void EngineLoop() {
    // Get some data from RawTelemetry
    RawTelemetry current{};
    RawTelemetry previousVD{};
    RawTelemetry lastData{};

    CalculatedVehicleDynamics vehicleDynamics{};
    bool haveTelemetry = false;
    bool vehicleDynamicsValid = false;
    double lastNewData = 0.0;
    GameState gameState = GameState::Waiting;

    // Without this Windows can turn a 1 ms sleep into 16 ms
    timeBeginPeriod(1);

    double nextFrame = NowMs();

    while (!g_quit) {
        double now = NowMs();
        if (now < nextFrame) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        nextFrame += FFB_INTERVAL;

        // Skip ahead if something took too long, like opening the wheel
        if (now - nextFrame > FFB_INTERVAL * 6) nextFrame = now + FFB_INTERVAL;

        TakePendingRequests(now);

        // Keep checking if the wheel has been plugged in
        if (!matchedDevice && !TrimCopy(targetDeviceName).empty() && now >= nextDeviceRetry &&
            deviceState == DeviceState::NotFound) {
            if (OpenDevice(false)) {
                LogMessage(L"[INFO] Wheel connected: " + deviceProductName);
            }
            nextDeviceRetry = now + 3000.0;
        }

        bool inputValid = PollDevice(now);
        lastInputValid = inputValid;

        if (matchedDevice && deviceHasFFB && inputValid && now >= nextEffectRetry &&
            (!constantForceEffect || !periodicVibrationEffect || !damperEffect || !springEffect)) {
            CreateMissingEffects();
            nextEffectRetry = now + 5000.0;
        }

        // Check to see if Telemetry is coming in
        // Only look for the game once a second while it's not running
        haveTelemetry = false;
        gameState = GameState::Waiting;
        if (IsTelemetryConnected() || now >= nextGameAttempt) {
            if (!ReadTelemetryData(current)) {
                nextGameAttempt = now + 1000.0;
                firstReadingVD = true;
                versionOK = versionWarned = false;
            }
            else if (!IsKnownVersion(current)) {
                if (versionWarned) gameState = GameState::WrongVersion;
            }
            else {
                haveTelemetry = true;
                gameState = GetGameState(current);
            }
        }

        // If the game crashes the data stops changing and the last force would stay on the wheel
        if (haveTelemetry && IsNewData(current, lastData)) {
            lastData = current;
            lastNewData = now;
        }
        bool stale = now - lastNewData > STALE_TIME;

        bool canRun = g_ffbEnabled && haveTelemetry && matchedDevice && inputValid;
        bool driving = canRun && gameState == GameState::Driving;

        // Damper and spring only while driving so the wheel is free when paused
        SyncEffect(damperEffect, damperStarted, driving && enableDamperEffect, L"Damper effect");
        SyncEffect(springEffect, springStarted, driving && enableSpringEffect, L"Spring effect");
        if (!(canRun && enableConstantForce)) {
            SyncEffect(constantForceEffect, constantStarted, false, L"Constant force");
        }
        if (!(driving && enableVibrationForce && !stale)) {
            StopPeriodicVibrationEffect(periodicVibrationEffect);
        }

        // Fade the main force in so coming out of pause in a corner doesn't snap the wheel
        if (driving && !stale) {
            fadeIn = (std::min)(fadeIn + FFB_INTERVAL / FADE_IN_TIME, 1.0);
        }
        else {
            fadeIn = 0.0;
        }

        vehicleDynamicsValid = false;
        if (haveTelemetry) {
            // Master force scale -> Keeping Hands Safe
            double masterForceScale = std::clamp(g_active.force / 100.0, 0.0, 1.0);
            double deadzoneForceScale = std::clamp(g_active.deadzone / 100.0, 0.0, 1.0);
            double constantForceScale = std::clamp(g_active.constantScale / 100.0, 0.0, 1.0);
            double vibrationForceScale = std::clamp(g_active.vibrationScale / 100.0, 0.0, 1.0);
            double brakingForceScale = (double)g_active.brakingScale;
            double weightForceScale = std::clamp(ParseScale(targetWeightScale, 1.0) / 100.0, 0.0, 1.0);
            double damperForceScale = std::clamp(g_active.damperScale / 100.0, 0.0, 1.0);

            // Update Effects
            if (damperEffect && damperStarted)
                UpdateDamperEffect(current.gp2_speedKmh, damperEffect, masterForceScale, damperForceScale);

            if (springEffect && springStarted)
                UpdateSpringEffect(springEffect, masterForceScale);

            vehicleDynamicsValid = CalculateVehicleDynamics(current, previousVD, firstReadingVD, vehicleDynamics);

            if (vehicleDynamicsValid) {
                // Start constant force once telemetry is valid
                if (canRun && enableConstantForce && constantForceEffect) {
                    SyncEffect(constantForceEffect, constantStarted, true, L"Constant force");

                    if (constantStarted && driving && stale) {
                        if (g_currentFFBForce != 0) {
                            LogMessage(L"[INFO] No new data from the game - sending zero force");
                            ZeroConstantForce();
                        }
                    }
                    else if (constantStarted) {
                        //This is what will add the "Constant Force" effect if all the calculations work.
                        ApplyConstantForceEffect(current,
                            vehicleDynamics, current.gp2_speedKmh, constantForceEffect, enableVibrationForce, enableWeightForce, enableRateLimit,
                            masterForceScale * fadeIn, deadzoneForceScale,
                            constantForceScale, vibrationForceScale, brakingForceScale, weightForceScale,
                            g_active.mode);
                    }
                }

                //create kerb effects
                if (driving && enableVibrationForce && !stale) {
                    ApplyPeriodicVibrationEffect(current, periodicVibrationEffect, enableVibrationForce, masterForceScale, vibrationForceScale);
                }

                // Update telemetry for display
                std::lock_guard<std::mutex> lock(displayMutex);

                //GP2 Telemetry
                displayData.gp2_isInRace = current.gp2_isInRace;
                displayData.gp2_isPlayer = current.gp2_isPlayer;
                displayData.gp2_isPaused = current.gp2_isPaused;
                displayData.gp2_isReplay = current.gp2_isReplay;
                displayData.gp2_isX86MenuOn = current.gp2_isX86MenuOn;
                displayData.gp2_deviceID = current.gp2_deviceID;

                displayData.gp2_speedKmh = current.gp2_speedKmh;
                displayData.gp2_stWheelAngle = current.gp2_stWheelAngle;
                displayData.gp2_tyreTurnAngle = current.gp2_tyreTurnAngle;
                displayData.gp2_slipAngleFront = current.gp2_slipAngleFront;
                displayData.gp2_slipAngleRear = current.gp2_slipAngleRear;

                displayData.gp2_magLat_lf = current.gp2_magLat_lf;
                displayData.gp2_magLat_rf = current.gp2_magLat_rf;

                displayData.gp2_magLong_lf = current.gp2_magLong_lf;
                displayData.gp2_magLong_rf = current.gp2_magLong_rf;

                displayData.gp2_surfaceType_lf = current.gp2_surfaceType_lf;
                displayData.gp2_surfaceType_rf = current.gp2_surfaceType_rf;
                displayData.gp2_surfaceType_lr = current.gp2_surfaceType_lr;
                displayData.gp2_surfaceType_rr = current.gp2_surfaceType_rr;

                displayData.gp2_rideHeights_lf = current.gp2_rideHeights_lf;
                displayData.gp2_rideHeights_rf = current.gp2_rideHeights_rf;
                displayData.gp2_rideHeights_lr = current.gp2_rideHeights_lr;
                displayData.gp2_rideHeights_rr = current.gp2_rideHeights_rr;

                displayData.gp2_wheelSpin_13C_lf = current.gp2_wheelSpin_13C_lf;
                displayData.gp2_wheelSpin_13C_rf = current.gp2_wheelSpin_13C_rf;
                displayData.gp2_wheelSpin_13C_lr = current.gp2_wheelSpin_13C_lr;
                displayData.gp2_wheelSpin_13C_rr = current.gp2_wheelSpin_13C_rr;

                displayData.gp2_notOnDamper_lf = current.gp2_notOnDamper_lf;
                displayData.gp2_notOnDamper_rf = current.gp2_notOnDamper_rf;
                displayData.gp2_notOnDamper_lr = current.gp2_notOnDamper_lr;
                displayData.gp2_notOnDamper_rr = current.gp2_notOnDamper_rr;

                displayData.gp2_calc_248_lf = current.gp2_calc_248_lf;
                displayData.gp2_calc_248_rf = current.gp2_calc_248_rf;
                displayData.gp2_calc_248_lr = current.gp2_calc_248_lr;
                displayData.gp2_calc_248_rr = current.gp2_calc_248_rr;

                displayData.gp2_wheel_2AC_lf = current.gp2_wheel_2AC_lf;
                displayData.gp2_wheel_2AC_rf = current.gp2_wheel_2AC_rf;
                displayData.gp2_wheel_2AC_lr = current.gp2_wheel_2AC_lr;
                displayData.gp2_wheel_2AC_rr = current.gp2_wheel_2AC_rr;

                // Vehicle dynamics data
                displayData.vd_lateralG = vehicleDynamics.lateralG;
                displayData.vd_directionVal = vehicleDynamics.directionVal;
                displayData.vd_frontLeftForce_N = vehicleDynamics.frontLeftForce_N;
                displayData.vd_frontRightForce_N = vehicleDynamics.frontRightForce_N;
                displayData.vd_frontLeftLong_N = vehicleDynamics.frontLeftLong_N;
                displayData.vd_frontRightLong_N = vehicleDynamics.frontRightLong_N;
                displayData.vd_frontLeftRealLong_N = vehicleDynamics.frontLeftRealLong_N;
                displayData.vd_frontRightRealLong_N = vehicleDynamics.frontRightRealLong_N;
                //displayData.vd_yaw = vehicleDynamics.yaw;
                displayData.vd_slip = vehicleDynamics.slip;
                displayData.vd_forceMagnitude = vehicleDynamics.forceMagnitude;

                // Individual tire forces
                displayData.vd_force_lf = vehicleDynamics.force_lf;
                displayData.vd_force_rf = vehicleDynamics.force_rf;
                displayData.vd_force_lr = vehicleDynamics.force_lr;
                displayData.vd_force_rr = vehicleDynamics.force_rr;

                // Aggregate forces
                displayData.vd_frontLateralForce = vehicleDynamics.frontLateralForce;
                displayData.vd_rearLateralForce = vehicleDynamics.rearLateralForce;
                displayData.vd_totalLateralForce = vehicleDynamics.totalLateralForce;
                displayData.vd_yawMoment = vehicleDynamics.yawMoment;
            }
        }

        if (!constantStarted) g_currentFFBForce = 0;

        // Update status for the settings window
        {
            std::lock_guard<std::mutex> lock(g_statusMutex);
            EngineStatus& st = g_status;
            st.deviceState = deviceState;
            st.deviceName = deviceProductName.empty() ? targetDeviceName : deviceProductName;
            st.deviceMessage = deviceMessage;
            st.deviceHasFFB = deviceHasFFB;

            st.gameState = gameState;
            st.physicsHz = haveTelemetry ? current.gp2_physicsHz : 0.0;

            st.ffbEnabled = g_ffbEnabled;
            st.constantRunning = constantStarted && driving;
            st.vibrationRunning = IsPeriodicVibrationRunning();
            st.damperRunning = damperStarted;
            st.springRunning = springStarted;
            st.ffbForce = g_currentFFBForce;

            if (vehicleDynamicsValid) {
                st.speedKmh = current.gp2_speedKmh;
                st.steeringDeg = current.gp2_stWheelAngle;
                st.tireLatLF = vehicleDynamics.frontLeftForce_N;
                st.tireLatRF = vehicleDynamics.frontRightForce_N;
                st.tireLongLF = vehicleDynamics.frontLeftRealLong_N;
                st.tireLongRF = vehicleDynamics.frontRightRealLong_N;
                st.surfaceLF = static_cast<int>(current.gp2_surfaceType_lf);
                st.surfaceRF = static_cast<int>(current.gp2_surfaceType_rf);
            }

            st.inputValid = inputValid;
            st.buttonCount = deviceButtonCount;
            for (int i = 0; i < numAxes; ++i) {
                st.axisPresent[i] = axisPresent[i];
                st.axisName[i] = axisName[i];
            }
            if (inputValid) {
                const LONG raw[numAxes] = { js.lX, js.lY, js.lZ, js.lRx, js.lRy, js.lRz, js.rglSlider[0], js.rglSlider[1] };
                for (int i = 0; i < numAxes; ++i) {
                    double range = (double)axisMax[i] - (double)axisMin[i];
                    double v = range > 0 ? ((double)raw[i] - (double)axisMin[i]) / range : 0.5;
                    st.axisValue[i] = std::clamp(v, 0.0, 1.0);
                }
                for (int b = 0; b < 128; ++b) st.buttons[b] = (js.rgbButtons[b] & 0x80) ? 1 : 0;
            }
            st.frame++;
        }
    }

    // Closing, let go of the wheel
    CloseDevice();
    timeEndPeriod(1);
}


// === Engine Functions ===

void Engine_Start(HWND coopWindow, const FFBSettings& settings) {
    if (g_running) return;

    QueryPerformanceFrequency(&qpcFreq);
    QueryPerformanceCounter(&qpcStart);

    g_coopWindow = coopWindow;
    {
        std::lock_guard<std::mutex> lock(g_pendingMutex);
        g_pendingSettings = settings;
        g_hasPending = true;
    }
    {
        std::lock_guard<std::mutex> lock(g_statusMutex);
        g_status = EngineStatus{};
        g_status.deviceState = DeviceState::Connecting;
    }
    deviceState = DeviceState::Connecting;
    g_quit = false;
    g_running = true;
    g_thread = std::thread(EngineLoop);
}

void Engine_Shutdown() {
    if (!g_running) return;
    g_quit = true;
    if (g_thread.joinable()) g_thread.join();
    ResetTelemetryConnection();
    if (directInput) {
        directInput->Release();
        directInput = nullptr;
    }
    g_running = false;
}

void Engine_UpdateSettings(const FFBSettings& settings) {
    std::lock_guard<std::mutex> lock(g_pendingMutex);
    g_pendingSettings = settings;
    g_hasPending = true;
}

void Engine_SetFFBEnabled(bool enabled) {
    if (g_ffbEnabled.exchange(enabled) != enabled) {
        LogMessage(enabled ? L"[INFO] Force feedback started by user" : L"[INFO] Force feedback stopped by user");
    }
}

void Engine_ReconnectDevice() {
    g_reconnectDevice = true;
}

EngineStatus Engine_GetStatus() {
    std::lock_guard<std::mutex> lock(g_statusMutex);
    return g_status;
}

DeviceState Engine_WaitForDevice(DWORD timeoutMs) {
    DWORD start = GetTickCount();
    while (GetTickCount() - start < timeoutMs) {
        EngineStatus st = Engine_GetStatus();
        if (st.deviceState != DeviceState::Connecting && st.frame > 0) return st.deviceState;
        Sleep(10);
    }
    return Engine_GetStatus().deviceState;
}
