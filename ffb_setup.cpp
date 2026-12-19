#include "ffb_setup.h"
#include <fstream>
#include <iostream>
#include "constant_force.h"
#include "telemetry_reader.h"
#include "settings.h"

/*
 * Copyright 2025 gplaps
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

extern IDirectInputEffect* constantForceEffect;

//settings from the ffb.ini
std::wstring targetDeviceName;
std::wstring targetGameVersion;
std::wstring targetForceSetting;
std::wstring targetDeadzoneSetting;
std::wstring targetInvertFFB;
std::wstring targetLimitEnabled;
std::wstring targetConstantEnabled;
std::wstring targetConstantScale;
std::wstring targetBrakingScale;
std::wstring targetVibrationEnabled;
std::wstring targetVibrationScale;
std::wstring targetWeightEnabled;
std::wstring targetWeightScale;
std::wstring targetDamperEnabled;
std::wstring targetDamperScale;
std::wstring targetSpringEnabled;
std::wstring targetTelemetryEnabled;
std::wstring targetLogEnabled;
std::wstring targetForceMode;

//device id from game
int g_gameDeviceID = -1;

void UpdateGameDeviceID(int deviceID) {
    g_gameDeviceID = deviceID + 1;  // index for my code starts at 1
    LogMessage(L"[INFO] Game device ID updated to: " + std::to_wstring(g_gameDeviceID));
}


IDirectInputDevice8* matchedDevice = nullptr;
LPDIRECTINPUT8 directInput = nullptr;

GUID matchedDeviceGuid = {};

// Collect attached game controllers into a list (index order = Game Controllers order)
static BOOL CALLBACK CollectDevicesCallback(const DIDEVICEINSTANCE* pdidInstance, VOID* pContext) {
    auto* list = static_cast<std::vector<ControllerInfo>*>(pContext);
    ControllerInfo info;
    info.name = pdidInstance->tszProductName;
    info.guid = pdidInstance->guidInstance;
    list->push_back(info);
    return DIENUM_CONTINUE;
}

std::vector<ControllerInfo> EnumerateControllers(LPDIRECTINPUT8 di) {
    std::vector<ControllerInfo> all;
    if (!di) return all;
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, CollectDevicesCallback, &all, DIEDFL_ATTACHEDONLY);

    // Second pass to flag which ones can do force feedback
    std::vector<ControllerInfo> ffb;
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, CollectDevicesCallback, &ffb, DIEDFL_ATTACHEDONLY | DIEDFL_FORCEFEEDBACK);
    for (auto& d : all) {
        for (const auto& f : ffb) {
            if (IsEqualGUID(d.guid, f.guid)) { d.hasFFB = true; break; }
        }
    }
    return all;
}

// Device lists for better error messages
void ListAvailableDevices() {
    if (directInput) {
        LogMessage(L"[INFO] Enumerating available game controllers:");
        auto list = EnumerateControllers(directInput);
        for (size_t i = 0; i < list.size(); ++i) {
            LogMessage(L"[INFO] Available device " + std::to_wstring(i + 1) + L": " + list[i].name +
                (list[i].hasFFB ? L"" : L" (no force feedback)"));
        }
        LogMessage(L"[INFO] Device enumeration complete");
    }
    else {
        LogMessage(L"[ERROR] DirectInput not initialized, cannot list devices");
    }
}

void ShowAvailableDevicesOnConsole() {
    if (directInput) {
        std::wcout << L"Available devices:" << std::endl;
        auto list = EnumerateControllers(directInput);
        for (size_t i = 0; i < list.size(); ++i) {
            std::wcout << L"  " << (i + 1) << L": " << list[i].name << std::endl;
        }
        std::wcout << L"You can use either the device name or index number in your INI file." << std::endl;
    }
    else {
        std::wcout << L"  (Could not enumerate devices - DirectInput not initialized)" << std::endl;
    }
}

// Search the ini file for settings and find what the user has set them to
// (parsing now lives in settings.cpp so the GUI can share it)
bool LoadFFBSettings(const std::wstring& filename) {
    FFBSettings s;
    if (!LoadSettingsFile(filename, s)) return false;
    SettingsToLegacyGlobals(s);
    return !targetDeviceName.empty();
}

// Kick-off DirectInput and open the device named in targetDeviceName
// (exact name first, otherwise a 1-based index like the console version)
bool InitializeDevice(bool verbose) {
    if (verbose) LogMessage(L"[INFO] Initializing DirectInput...");

    if (!directInput) {
        HRESULT hr = DirectInput8Create(GetModuleHandle(NULL), DIRECTINPUT_VERSION, IID_IDirectInput8, (VOID**)&directInput, NULL);
        if (FAILED(hr)) {
            LogMessage(L"[ERROR] DirectInput8Create failed: 0x" + std::to_wstring(hr));
            directInput = nullptr;
            return false;
        }
    }

    if (verbose) LogMessage(L"[INFO] Searching for device: " + targetDeviceName);
    auto list = EnumerateControllers(directInput);

    const ControllerInfo* chosen = nullptr;
    for (const auto& d : list) {
        if (d.name == targetDeviceName) { chosen = &d; break; }
    }
    if (!chosen) {
        try {
            size_t used = 0;
            int targetIndex = std::stoi(targetDeviceName, &used);
            if (used == targetDeviceName.size() && targetIndex >= 1 && targetIndex <= (int)list.size()) {
                chosen = &list[targetIndex - 1];
                if (verbose) LogMessage(L"[INFO] Found matching device by index " + std::to_wstring(targetIndex) + L": " + chosen->name);
            }
        }
        catch (const std::exception&) {
            // targetDeviceName is not a number, that's fine
        }
    }
    else if (verbose) {
        LogMessage(L"[INFO] Found matching device by name: " + chosen->name);
    }

    if (!chosen) {
        if (verbose) LogMessage(L"[ERROR] Device not found: " + targetDeviceName);
        return false;
    }

    HRESULT hr = directInput->CreateDevice(chosen->guid, &matchedDevice, nullptr);
    if (FAILED(hr) || !matchedDevice) {
        LogMessage(L"[ERROR] Failed to create device: 0x" + std::to_wstring(hr));
        matchedDevice = nullptr;
        return false;
    }
    matchedDeviceGuid = chosen->guid;

    if (verbose) LogMessage(L"[INFO] Device initialization successful");
    return true;
}
