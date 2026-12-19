#pragma once

// Loads and saves ffb.ini

// === Standard Includes ===
#include <string>
#include <vector>

// === Force Modes ===
// The math for these is in forces/constant_force.cpp
enum class ForceMode {
    Classic, // the original GP2FFB formula
    Icr2Style, // same formula as the Papy app
    Modern // steering torque like current sims, goes light at the limit
};

struct ForceModeInfo {
    ForceMode mode;
    const wchar_t* code; // what goes in ffb.ini
    const wchar_t* label;
    const wchar_t* help; // shown under the drop down
};

const std::vector<ForceModeInfo>& GetForceModes();
std::wstring GetForceModeLabel(ForceMode mode);

// === Settings from the ffb.ini ===
struct FFBSettings {
    std::wstring device; // name or index from Game Controllers
    ForceMode mode = ForceMode::Classic;
    int force = 25; // 0 - 100 %
    int deadzone = 0; // 0 - 100
    bool invert = false;
    bool limit = false;
    bool constant = true;
    int constantScale = 100; // 0 - 100 %
    int brakingScale = 50; // 0 - 200 %
    bool vibration = true; // kerbs
    int vibrationScale = 25; // 0 - 100 %
    bool damper = true;
    int damperScale = 50; // 0 - 100 %
    bool spring = false; // legacy
    bool telemetry = true;
    bool log = false;

    // Old settings, still here so old ini files work
    std::wstring weightEnabled = L"false";
    std::wstring weightScale = L"1.0";
};

// Max values for the sliders
const int maxForceValue = 100;
const int maxDeadzoneValue = 100;
const int maxConstantScale = 100;
const int maxBrakingScale = 200;
const int maxVibrationScale = 100;
const int maxDamperScale = 100;

// === Load & Save Functions ===

// Anything missing from the ini keeps its default
bool LoadSettingsFile(const std::wstring& path, FFBSettings& out);

// Only changes the values, so comments in the ini stay
// Makes a new ffb.ini if there isn't one
bool SaveSettingsFile(const std::wstring& path, const FFBSettings& s);

// Copy settings into the old "target" strings
// Only call this from the FFB loop!
void SettingsToLegacyGlobals(const FFBSettings& s);

// Find ffb.ini
std::wstring ResolveSettingsPath();

// Text helpers
std::wstring ToLowerCopy(const std::wstring& s);
std::wstring TrimCopy(const std::wstring& s);
