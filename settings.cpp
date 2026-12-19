// Loads and saves ffb.ini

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
#include <cmath>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

// === Windows & DirectInput ===
#include <windows.h>

// === Project Includes ===
#include "settings.h"
#include "ffb_setup.h"

// === Force Modes ===

const std::vector<ForceModeInfo>& GetForceModes() {
    static const std::vector<ForceModeInfo> modes = {
        { ForceMode::Icr2Style, L"NEW", L"New Feel",
            L"Revamped Feeling with proper Kerb and Weight feel" },
        { ForceMode::Classic, L"Classic", L"Classic (0.4.4)",
            L"The original GP2FFB" },

        //{ ForceMode::Modern, L"Modern", L"Modern sim style",
        //    L"Goes light when the front tires reach their limit. Start with a low force!" },
    };
    return modes;
}

std::wstring GetForceModeLabel(ForceMode mode) {
    for (const auto& m : GetForceModes()) {
        if (m.mode == mode) return m.label;
    }
    return L"?";
}

// === Text Helpers ===

std::wstring ToLowerCopy(const std::wstring& s) {
    std::wstring r = s;
    for (wchar_t& c : r) c = static_cast<wchar_t>(towlower(c));
    return r;
}

std::wstring TrimCopy(const std::wstring& s) {
    const wchar_t* ws = L" \t\r\n";
    size_t b = s.find_first_not_of(ws);
    if (b == std::wstring::npos) return L"";
    size_t e = s.find_last_not_of(ws);
    return s.substr(b, e - b + 1);
}

static bool ParseBool(const std::wstring& v, bool fallback) {
    std::wstring l = ToLowerCopy(TrimCopy(v));
    if (l == L"true" || l == L"1" || l == L"yes" || l == L"on") return true;
    if (l == L"false" || l == L"0" || l == L"no" || l == L"off") return false;
    return fallback;
}

static int ParseInt(const std::wstring& v, int fallback, int minV, int maxV) {
    std::wstring t = TrimCopy(v);
    if (t.empty()) return fallback;
    wchar_t* end = nullptr;
    double d = wcstod(t.c_str(), &end);
    if (end == t.c_str()) return fallback; // not a number
    long r = std::lround(d);
    if (r < minV) r = minV;
    if (r > maxV) r = maxV;
    return static_cast<int>(r);
}

static ForceMode ParseMode(const std::wstring& v, ForceMode fallback) {
    std::wstring l = ToLowerCopy(TrimCopy(v));
    if (l.rfind(L"new", 0) == 0 || l.rfind(L"papy", 0) == 0) return ForceMode::Icr2Style;
    if (l.rfind(L"modern", 0) == 0) return ForceMode::Modern;
    if (l.rfind(L"classic", 0) == 0) return ForceMode::Classic;
    return fallback;
}

static const wchar_t* ModeText(ForceMode mode) {
    for (const auto& m : GetForceModes()) {
        if (m.mode == mode) return m.code;
    }
    return L"Classic";
}

static const wchar_t* BoolText(bool b) {
    return b ? L"true" : L"false";
}

// === Read & Write the File ===

// Notepad can save in a few different formats so check which one it is
enum class IniEncoding {
    Utf8,
    Utf8Bom,
    Ansi,
    Utf16Bom
};

static bool ReadTextFile(const std::wstring& path, std::wstring& text, IniEncoding& enc) {
    std::ifstream f(path.c_str(), std::ios::binary);
    if (!f) return false;
    std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    text.clear();
    enc = IniEncoding::Utf8;

    if (bytes.size() >= 2 && (unsigned char)bytes[0] == 0xFF && (unsigned char)bytes[1] == 0xFE) {
        enc = IniEncoding::Utf16Bom;
        size_t n = (bytes.size() - 2) / 2;
        text.resize(n);
        for (size_t i = 0; i < n; ++i) {
            text[i] = static_cast<wchar_t>((unsigned char)bytes[2 + i * 2] | ((unsigned char)bytes[3 + i * 2] << 8));
        }
        return true;
    }

    size_t start = 0;
    if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF) {
        enc = IniEncoding::Utf8Bom;
        start = 3;
    }
    if (bytes.size() == start) return true;

    const char* src = bytes.data() + start;
    int srcLen = static_cast<int>(bytes.size() - start);

    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, srcLen, nullptr, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) {
        // Not UTF-8, probably saved with an old Notepad
        cp = CP_ACP;
        enc = IniEncoding::Ansi;
        n = MultiByteToWideChar(CP_ACP, 0, src, srcLen, nullptr, 0);
        if (n <= 0) return false;
    }
    text.resize(n);
    MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, src, srcLen, &text[0], n);
    return true;
}

static bool WriteTextFile(const std::wstring& path, const std::wstring& text, IniEncoding enc) {
    std::string bytes;
    if (enc == IniEncoding::Utf16Bom) {
        bytes.push_back((char)0xFF);
        bytes.push_back((char)0xFE);
        for (wchar_t c : text) {
            bytes.push_back(static_cast<char>(c & 0xFF));
            bytes.push_back(static_cast<char>((c >> 8) & 0xFF));
        }
    }
    else {
        if (enc == IniEncoding::Utf8Bom) bytes = "\xEF\xBB\xBF";
        UINT cp = (enc == IniEncoding::Ansi) ? CP_ACP : CP_UTF8;
        if (!text.empty()) {
            int n = WideCharToMultiByte(cp, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
            if (n <= 0) return false;
            std::string conv(n, '\0');
            WideCharToMultiByte(cp, 0, text.data(), static_cast<int>(text.size()), &conv[0], n, nullptr, nullptr);
            bytes += conv;
        }
    }

    // Write to a temp file first so a crash can't leave half an ini
    std::wstring tmp = path + L".tmp";
    {
        std::ofstream f(tmp.c_str(), std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!f) return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

static std::vector<std::wstring> SplitLines(const std::wstring& text) {
    std::vector<std::wstring> lines;
    std::wstring cur;
    for (size_t i = 0; i < text.size(); ++i) {
        wchar_t c = text[i];
        if (c == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n') ++i;
            lines.push_back(cur);
            cur.clear();
        }
        else if (c == L'\n') {
            lines.push_back(cur);
            cur.clear();
        }
        else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

// Split "Key: value", skips comments and blank lines
static bool SplitKeyValue(const std::wstring& line, std::wstring& key, std::wstring& value) {
    std::wstring t = TrimCopy(line);
    if (t.empty() || t[0] == L'#' || t[0] == L';') return false;
    size_t colon = t.find(L':');
    if (colon == std::wstring::npos) return false;
    key = TrimCopy(t.substr(0, colon));
    value = TrimCopy(t.substr(colon + 1));
    return !key.empty();
}

// === Load Settings ===

static void ApplyKey(FFBSettings& s, const std::wstring& keyRaw, const std::wstring& v) {
    std::wstring k = ToLowerCopy(keyRaw);
    if (k == L"device")
        s.device = v;
    else if (k == L"force mode")
        s.mode = ParseMode(v, s.mode);
    else if (k == L"force")
        s.force = ParseInt(v, s.force, 0, maxForceValue);
    else if (k == L"deadzone")
        s.deadzone = ParseInt(v, s.deadzone, 0, maxDeadzoneValue);
    else if (k == L"invert")
        s.invert = ParseBool(v, s.invert);
    else if (k == L"limit")
        s.limit = ParseBool(v, s.limit);
    else if (k == L"constant")
        s.constant = ParseBool(v, s.constant);
    else if (k == L"constant scale")
        s.constantScale = ParseInt(v, s.constantScale, 0, maxConstantScale);
    else if (k == L"braking scale")
        s.brakingScale = ParseInt(v, s.brakingScale, 0, 1000);
    else if (k == L"vibration")
        s.vibration = ParseBool(v, s.vibration);
    else if (k == L"vibration scale")
        s.vibrationScale = ParseInt(v, s.vibrationScale, 0, maxVibrationScale);
    else if (k == L"damper")
        s.damper = ParseBool(v, s.damper);
    else if (k == L"damper scale")
        s.damperScale = ParseInt(v, s.damperScale, 0, maxDamperScale);
    else if (k == L"spring")
        s.spring = ParseBool(v, s.spring);
    else if (k == L"telemetry")
        s.telemetry = ParseBool(v, s.telemetry);
    else if (k == L"log")
        s.log = ParseBool(v, s.log);
    else if (k == L"weight")
        s.weightEnabled = v;
    else if (k == L"weight scale")
        s.weightScale = v;
}

bool LoadSettingsFile(const std::wstring& path, FFBSettings& out) {
    std::wstring text;
    IniEncoding enc;
    if (!ReadTextFile(path, text, enc)) return false;

    for (const auto& line : SplitLines(text)) {
        std::wstring k, v;
        if (SplitKeyValue(line, k, v)) ApplyKey(out, k, v);
    }
    return true;
}

// === Save Settings ===

struct KeyValue {
    const wchar_t* key;
    std::wstring value;
};

static std::vector<KeyValue> ManagedValues(const FFBSettings& s) {
    return {
        { L"Device", s.device },
        { L"Force Mode", ModeText(s.mode) },
        { L"Force", std::to_wstring(s.force) },
        { L"Deadzone", std::to_wstring(s.deadzone) },
        { L"Invert", BoolText(s.invert) },
        { L"Limit", BoolText(s.limit) },
        { L"Constant", BoolText(s.constant) },
        { L"Constant Scale", std::to_wstring(s.constantScale) },
        { L"Braking Scale", std::to_wstring(s.brakingScale) },
        { L"Vibration", BoolText(s.vibration) },
        { L"Vibration Scale", std::to_wstring(s.vibrationScale) },
        { L"Damper", BoolText(s.damper) },
        { L"Damper Scale", std::to_wstring(s.damperScale) },
        { L"Telemetry", BoolText(s.telemetry) },
        { L"Log", BoolText(s.log) },
        { L"Spring", BoolText(s.spring) },
    };
}

// Used to make a new ffb.ini if there isn't one
static std::wstring DefaultIniText(const FFBSettings& s) {
    std::wostringstream o;
    o << L"#FFB for x86GP2 USE AT YOUR OWN RISK\r\n"
      << L"\r\n"
      << L"Device: " << s.device << L"\r\n"
      << L"#list your device here with the exact name it uses in the game controllers menu\r\n"
      << L"#you can also use the device index (1, 2, 3, 4 etc) instead\r\n"
      << L"\r\n"
      << L"Force: " << s.force << L"\r\n"
      << L"#Master toggle for what % of force do you want? 1 - 100\r\n"
      << L"\r\n"
      << L"Force Mode: " << ModeText(s.mode) << L"\r\n"
      << L"#How the main force is calculated\r\n"
      << L"#'Classic' is the original GP2FFB feel\r\n"
      << L"#'ICR2' uses the same maths as the Papy app\r\n"
      << L"#'Modern' works like current sims, the wheel goes light when the front tires reach their limit\r\n"
      << L"#Start with a low force when you try another mode!\r\n"
      << L"\r\n"
      << L"Deadzone: " << s.deadzone << L"\r\n"
      << L"#add a deadzone where small forces do not apply (0 - 100)\r\n"
      << L"\r\n"
      << L"Invert: " << BoolText(s.invert) << L"\r\n"
      << L"#changes the direction of the ffb. Change this to 'true' if your wheel pulls in the wrong direction\r\n"
      << L"\r\n"
      << L"Limit: " << BoolText(s.limit) << L"\r\n"
      << L"#this limits the effect refresh rate to be more compatible with older or Belt-drive wheels\r\n"
      << L"#give it a try if you get really abrupt forces or no force at all\r\n"
      << L"\r\n"
      << L"\r\n"
      << L"# === Effect Mix ===\r\n"
      << L"#Each effect can be turned on or off with the main toggle ('true' or 'false')\r\n"
      << L"#Scale settings will control balance for that given force. I personally tuned it at 100% for all of them\r\n"
      << L"\r\n"
      << L"Constant: " << BoolText(s.constant) << L"\r\n"
      << L"Constant Scale: " << s.constantScale << L"\r\n"
      << L"#General main effect which will add force to the wheel to simulate G load, this is the main force\r\n"
      << L"\r\n"
      << L"Braking Scale: " << s.brakingScale << L"\r\n"
      << L"#How much Braking/Accelerating effects forces. Tune this if you want to feel the brake pedal more or less (can go above 100%).\r\n"
      << L"\r\n"
      << L"Vibration: " << BoolText(s.vibration) << L"\r\n"
      << L"Vibration Scale: " << s.vibrationScale << L"\r\n"
      << L"#Adds and scales vibration effects when running over kerbs\r\n"
      << L"\r\n"
      << L"Damper: " << BoolText(s.damper) << L"\r\n"
      << L"Damper Scale: " << s.damperScale << L"\r\n"
      << L"#Damper adds friction to the wheel at slow speed (under 120kph) to give it weight on the ground\r\n"
      << L"\r\n"
      << L"\r\n"
      << L"#=== Other Settings ===\r\n"
      << L"\r\n"
      << L"Telemetry: " << BoolText(s.telemetry) << L"\r\n"
      << L"#shows speed and other physics data on the screen\r\n"
      << L"\r\n"
      << L"Log: " << BoolText(s.log) << L"\r\n"
      << L"#will log messages to a ffblog.txt file for debugging\r\n"
      << L"\r\n"
      << L"\r\n"
      << L"#~Legacy Effects~\r\n"
      << L"\r\n"
      << L"Spring: " << BoolText(s.spring) << L"\r\n"
      << L"#Spring adds a centering force to the wheel unrelated to physics\r\n"
      << L"#I recommend keeping this off unless you just like the wheel to center itself not based on physics\r\n";
    return o.str();
}

bool SaveSettingsFile(const std::wstring& path, const FFBSettings& s) {
    std::wstring text;
    IniEncoding enc = IniEncoding::Utf8;
    if (!ReadTextFile(path, text, enc)) {
        return WriteTextFile(path, DefaultIniText(s), IniEncoding::Utf8);
    }

    auto values = ManagedValues(s);
    std::set<std::wstring> written;

    std::vector<std::wstring> lines = SplitLines(text);
    for (auto& line : lines) {
        std::wstring k, v;
        if (!SplitKeyValue(line, k, v)) continue;
        std::wstring kl = ToLowerCopy(k);
        for (const auto& kv : values) {
            if (ToLowerCopy(kv.key) == kl) {
                // If a setting is in there twice they both get the new value
                line = k + L": " + kv.value;
                written.insert(kl);
                break;
            }
        }
    }

    // Add anything which wasn't in the ini yet
    bool appendedHeader = false;
    for (const auto& kv : values) {
        if (written.count(ToLowerCopy(kv.key))) continue;
        if (!appendedHeader) {
            lines.push_back(L"");
            lines.push_back(L"#=== Added by the FFB settings window ===");
            appendedHeader = true;
        }
        lines.push_back(std::wstring(kv.key) + L": " + kv.value);
    }

    std::wstring outText;
    for (size_t i = 0; i < lines.size(); ++i) {
        outText += lines[i];
        if (i + 1 < lines.size()) outText += L"\r\n";
    }
    if (!text.empty() && (text.back() == L'\n' || text.back() == L'\r')) outText += L"\r\n";

    return WriteTextFile(path, outText, enc);
}

// === Old Settings Strings ===
// The force code still reads some of these

void SettingsToLegacyGlobals(const FFBSettings& s) {
    targetDeviceName = s.device;
    targetGameVersion = L"x86GP2";
    targetForceMode = ModeText(s.mode);
    targetForceSetting = std::to_wstring(s.force);
    targetDeadzoneSetting = std::to_wstring(s.deadzone);
    targetInvertFFB = BoolText(s.invert);
    targetLimitEnabled = BoolText(s.limit);
    targetConstantEnabled = BoolText(s.constant);
    targetConstantScale = std::to_wstring(s.constantScale);
    targetBrakingScale = std::to_wstring(s.brakingScale);
    targetVibrationEnabled = BoolText(s.vibration);
    targetVibrationScale = std::to_wstring(s.vibrationScale);
    targetWeightEnabled = s.weightEnabled;
    targetWeightScale = s.weightScale;
    targetDamperEnabled = BoolText(s.damper);
    targetDamperScale = std::to_wstring(s.damperScale);
    targetSpringEnabled = BoolText(s.spring);
    targetTelemetryEnabled = BoolText(s.telemetry);
    targetLogEnabled = BoolText(s.log);
}

// === Find ffb.ini ===

static bool FileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring ResolveSettingsPath() {
    wchar_t buf[MAX_PATH * 2] = {};

    // Check the current folder first, same as before
    if (FileExists(L"ffb.ini")) {
        if (GetFullPathNameW(L"ffb.ini", MAX_PATH * 2, buf, nullptr)) return buf;
        return L"ffb.ini";
    }

    // Otherwise check next to the exe
    if (GetModuleFileNameW(nullptr, buf, MAX_PATH * 2)) {
        std::wstring exe = buf;
        size_t slash = exe.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            return exe.substr(0, slash + 1) + L"ffb.ini";
        }
    }
    return L"ffb.ini";
}
