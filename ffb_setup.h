#pragma once

// === Windows & DirectInput ===
#include <windows.h>
#include <dinput.h>

// === Standard Includes ===
#include <string>
#include <vector>

// === Forward Declarations ===
extern std::wstring targetDeviceName;
extern std::wstring targetGameVersion;

extern std::wstring targetForceSetting;
extern std::wstring targetDeadzoneSetting;
extern std::wstring targetInvertFFB;
extern std::wstring targetLimitEnabled;
extern std::wstring targetConstantEnabled;
extern std::wstring targetConstantScale;
extern std::wstring targetBrakingScale;
extern std::wstring targetVibrationEnabled;
extern std::wstring targetVibrationScale;
extern std::wstring targetWeightEnabled;
extern std::wstring targetWeightScale;
extern std::wstring targetDamperEnabled;
extern std::wstring targetDamperScale;
extern std::wstring targetSpringEnabled;
extern std::wstring targetTelemetryEnabled;
extern std::wstring targetLogEnabled;
extern std::wstring targetForceMode;



extern IDirectInputDevice8* matchedDevice;
extern LPDIRECTINPUT8 directInput;
extern GUID matchedDeviceGuid;

// A game controller as Windows reports it
struct ControllerInfo {
    std::wstring name;
    GUID guid;
    bool hasFFB = false;
};

// Include logging
void LogMessage(const std::wstring& msg);
void ListAvailableDevices();
void ShowAvailableDevicesOnConsole();

// Lists attached game controllers using the given DirectInput instance
std::vector<ControllerInfo> EnumerateControllers(LPDIRECTINPUT8 di);

// === FFB Setup Functions ===
bool LoadFFBSettings(const std::wstring& filename);
bool InitializeDevice(bool verbose = true);

void UpdateGameDeviceID(int deviceID);
