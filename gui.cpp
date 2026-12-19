// File: gui.cpp
// Settings / status window UI that allows real-time editing and ini management
//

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
#include <cstdio>
#include <deque>
#include <fstream>
#include <map>
#include <string>
#include <vector>

// === Windows & DirectInput ===
#include <windows.h>
#include <commctrl.h>
#include <dinput.h>

// === Project Includes ===
#include "gui.h"
#include "engine.h"
#include "ffb_setup.h"
#include "settings.h"

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif


// === Window Name ===
static const wchar_t* windowClass = L"GP2FFBSettingsWindow";
static const wchar_t* windowTitle = L"GP2 FFB 0.5.0 BETA";

// === Control IDs ===
enum : int {
    IDC_LED_WHEEL = 100,
    IDC_LED_GAME,
    IDC_LED_FFB,
    IDC_BTN_STARTSTOP,

    IDC_COMBO_DEVICE = 200,
    IDC_BTN_RESCAN,
    IDC_COMBO_MODE,
    IDC_TXT_MODE,

    IDC_SLIDER_FORCE = 300,
    IDC_SLIDER_DEADZONE,
    IDC_SLIDER_CONSTANT,
    IDC_SLIDER_BRAKING,
    IDC_SLIDER_VIBRATION,
    IDC_SLIDER_DAMPER,
    IDC_VALUE_FORCE = 320,
    IDC_VALUE_DEADZONE,
    IDC_VALUE_CONSTANT,
    IDC_VALUE_BRAKING,
    IDC_VALUE_VIBRATION,
    IDC_VALUE_DAMPER,

    IDC_CHK_CONSTANT = 400,
    IDC_CHK_VIBRATION,
    IDC_CHK_DAMPER,
    IDC_CHK_INVERT,
    IDC_CHK_LIMIT,
    IDC_CHK_SPRING,
    IDC_CHK_TELEMETRY,
    IDC_CHK_LOG,

    IDC_BAR_STEER = 500,
    IDC_BAR_FFB,
    IDC_BAR_AXIS0, // one for each axis
    IDC_LBL_AXIS0 = 520, // one for each axis
    IDC_TXT_BUTTONS = 530,

    IDC_TEL_VALUE0 = 600, // one for each line
    IDC_TEL_LABEL0 = 620, // one for each line
    IDC_TEL_HIDDEN = 640,

    IDC_LOG = 700,
};

const int axisRows = 5;
const int telemetryRows = 6;

enum : UINT_PTR {
    TIMER_UI = 1,
    TIMER_SAVE = 2,
};

// === Window State ===
static HINSTANCE g_hInst = nullptr;
static HWND g_hMain = nullptr;
static HWND g_hTooltip = nullptr;
static HFONT g_font = nullptr;
static HFONT g_fontBold = nullptr;
static HFONT g_fontBig = nullptr;
static int g_dpi = 96;

static FFBSettings g_settings;
static std::wstring g_iniPath;
static bool g_iniFound = false;
static bool g_dirty = false;
static bool g_suppressEvents = false; // true while we fill in the controls ourselves
static bool g_ffbOn = true;

static LPDIRECTINPUT8 g_guiDI = nullptr; // only used to list devices
static std::vector<std::wstring> g_deviceComboValues;

static uint64_t g_logSeq = 0;
static std::deque<std::wstring> g_recentLog;
static int g_uiTick = 0;

// Bars for the wheel inputs
struct BarState {
    bool centered = false; // goes left and right from the middle
    bool active = false;
    double value = 0.0;
    std::wstring text;
    COLORREF color = RGB(0, 120, 215);
};
static std::map<int, BarState> g_bars;

// Status lights at the top
struct LedState {
    COLORREF color = RGB(150, 150, 150);
    std::wstring text;
};
static std::map<int, LedState> g_leds;

const COLORREF colorGreen = RGB(40, 167, 69);
const COLORREF colorAmber = RGB(230, 160, 0);
const COLORREF colorRed = RGB(210, 50, 50);
const COLORREF colorGrey = RGB(150, 150, 150);
const COLORREF colorBlue = RGB(0, 120, 215);
const COLORREF colorOrange = RGB(235, 120, 20);

// === Helpers ===

// Scale for high DPI screens
static int S(int v) {
    return MulDiv(v, g_dpi, 96);
}

static HWND Ctl(int id) {
    return GetDlgItem(g_hMain, id);
}

static HWND Make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, HFONT font = nullptr) {
    HWND hwnd = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
        S(x), S(y), S(w), S(h), g_hMain, (HMENU)(INT_PTR)id, g_hInst, nullptr);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)(font ? font : g_font), TRUE);
    return hwnd;
}

static HWND MakeGroup(const wchar_t* text, int x, int y, int w, int h) {
    return Make(L"BUTTON", text, BS_GROUPBOX, x, y, w, h, -1, g_fontBold);
}

static HWND MakeLabel(const wchar_t* text, int x, int y, int w, int h, int id = -1) {
    return Make(L"STATIC", text, SS_LEFT | SS_NOPREFIX, x, y, w, h, id);
}

static void SetTextIfChanged(HWND hwnd, const std::wstring& text) {
    if (!hwnd) return;
    wchar_t buf[512];
    GetWindowTextW(hwnd, buf, 512);
    if (text != buf) SetWindowTextW(hwnd, text.c_str());
}

static void AddTooltip(int id, const wchar_t* text) {
    HWND ctl = Ctl(id);
    if (!g_hTooltip || !ctl) return;
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = g_hMain;
    ti.uId = (UINT_PTR)ctl;
    ti.lpszText = const_cast<wchar_t*>(text);
    SendMessageW(g_hTooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

static std::wstring Fmt(const wchar_t* fmt, double v) {
    wchar_t buf[64];
    swprintf(buf, 64, fmt, v);
    return buf;
}

static void SetBar(int id, bool active, double value, const std::wstring& text) {
    BarState& b = g_bars[id];
    bool changed = b.active != active || b.text != text || std::fabs(b.value - value) > 0.002;
    b.active = active;
    b.value = value;
    b.text = text;
    if (changed) InvalidateRect(Ctl(id), nullptr, FALSE);
}

static void SetLed(int id, COLORREF color, const std::wstring& text) {
    LedState& l = g_leds[id];
    if (l.color != color || l.text != text) {
        l.color = color;
        l.text = text;
        InvalidateRect(Ctl(id), nullptr, FALSE);
    }
}

// === Drawing ===

static void DrawBar(const DRAWITEMSTRUCT* di, const BarState& b) {
    RECT rc = di->rcItem;
    int w = rc.right - rc.left, h = rc.bottom - rc.top;

    HDC mem = CreateCompatibleDC(di->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(di->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    RECT r = { 0, 0, w, h };
    FillRect(mem, &r, GetSysColorBrush(COLOR_WINDOW));

    if (b.active) {
        HBRUSH fill = CreateSolidBrush(b.color);
        RECT f = r;
        if (b.centered) {
            double v = std::clamp(b.value, -1.0, 1.0);
            int mid = w / 2;
            int end = mid + (int)std::lround(v * (w / 2 - 1));
            f.left = (std::min)(mid, end);
            f.right = (std::max)(mid, end);
        }
        else {
            f.right = (int)std::lround(std::clamp(b.value, 0.0, 1.0) * w);
        }
        if (f.right > f.left) FillRect(mem, &f, fill);
        DeleteObject(fill);
    }

    if (b.centered && b.active) {
        HPEN pen = CreatePen(PS_SOLID, 1, GetSysColor(COLOR_3DSHADOW));
        HGDIOBJ oldPen = SelectObject(mem, pen);
        MoveToEx(mem, w / 2, 0, nullptr);
        LineTo(mem, w / 2, h);
        SelectObject(mem, oldPen);
        DeleteObject(pen);
    }

    FrameRect(mem, &r, GetSysColorBrush(COLOR_3DSHADOW));

    if (!b.text.empty()) {
        SetBkMode(mem, TRANSPARENT);
        SetTextColor(mem, b.active ? GetSysColor(COLOR_WINDOWTEXT) : GetSysColor(COLOR_GRAYTEXT));
        HGDIOBJ oldFont = SelectObject(mem, g_font);
        DrawTextW(mem, b.text.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(mem, oldFont);
    }

    BitBlt(di->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static void DrawLed(const DRAWITEMSTRUCT* di, const LedState& l) {
    RECT rc = di->rcItem;
    int w = rc.right - rc.left, h = rc.bottom - rc.top;

    HDC mem = CreateCompatibleDC(di->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(di->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    RECT r = { 0, 0, w, h };
    FillRect(mem, &r, GetSysColorBrush(COLOR_BTNFACE));

    int d = S(12);
    int top = (h - d) / 2;
    HBRUSH brush = CreateSolidBrush(l.color);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(GetRValue(l.color) * 3 / 4, GetGValue(l.color) * 3 / 4, GetBValue(l.color) * 3 / 4));
    HGDIOBJ ob = SelectObject(mem, brush);
    HGDIOBJ op = SelectObject(mem, pen);
    Ellipse(mem, S(2), top, S(2) + d, top + d);
    SelectObject(mem, ob);
    SelectObject(mem, op);
    DeleteObject(brush);
    DeleteObject(pen);

    RECT t = r;
    t.left = S(2) + d + S(8);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, GetSysColor(COLOR_BTNTEXT));
    HGDIOBJ oldFont = SelectObject(mem, g_font);
    DrawTextW(mem, l.text.c_str(), -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(mem, oldFont);

    BitBlt(di->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// === Sliders & Checkboxes ===

struct SliderDef {
    int sliderId;
    int valueId;
    int maxValue;
    int FFBSettings::* field;
};

const SliderDef sliderList[] = {
    { IDC_SLIDER_FORCE, IDC_VALUE_FORCE, maxForceValue, &FFBSettings::force },
    { IDC_SLIDER_DEADZONE, IDC_VALUE_DEADZONE, maxDeadzoneValue, &FFBSettings::deadzone },
    { IDC_SLIDER_CONSTANT, IDC_VALUE_CONSTANT, maxConstantScale, &FFBSettings::constantScale },
    { IDC_SLIDER_BRAKING, IDC_VALUE_BRAKING, maxBrakingScale, &FFBSettings::brakingScale },
    { IDC_SLIDER_VIBRATION, IDC_VALUE_VIBRATION, maxVibrationScale, &FFBSettings::vibrationScale },
    { IDC_SLIDER_DAMPER, IDC_VALUE_DAMPER, maxDamperScale, &FFBSettings::damperScale },
};

struct CheckDef {
    int id;
    bool FFBSettings::* field;
};

const CheckDef checkList[] = {
    { IDC_CHK_CONSTANT, &FFBSettings::constant },
    { IDC_CHK_VIBRATION, &FFBSettings::vibration },
    { IDC_CHK_DAMPER, &FFBSettings::damper },
    { IDC_CHK_INVERT, &FFBSettings::invert },
    { IDC_CHK_LIMIT, &FFBSettings::limit },
    { IDC_CHK_SPRING, &FFBSettings::spring },
    { IDC_CHK_TELEMETRY, &FFBSettings::telemetry },
    { IDC_CHK_LOG, &FFBSettings::log },
};

static void UpdateSliderLabel(const SliderDef& d) {
    SetTextIfChanged(Ctl(d.valueId), std::to_wstring(g_settings.*d.field) + L"%");
}

static void SaveNow() {
    KillTimer(g_hMain, TIMER_SAVE);
    if (!g_dirty) return;
    if (SaveSettingsFile(g_iniPath, g_settings)) {
        g_dirty = false;
        if (!g_iniFound) {
            LogMessage(L"[INFO] Created " + g_iniPath);
            g_iniFound = true;
        }
    }
    else {
        LogMessage(L"[ERROR] Could not save " + g_iniPath + L" - is it read-only?");
    }
}

// Use the new settings now and save the ini a moment later
static void OnSettingsChanged() {
    Engine_UpdateSettings(g_settings);
    g_dirty = true;
    SetTimer(g_hMain, TIMER_SAVE, 700, nullptr);
}

static void ShowTelemetryPanel(bool show) {
    for (int i = 0; i < telemetryRows; ++i) {
        ShowWindow(Ctl(IDC_TEL_LABEL0 + i), show ? SW_SHOW : SW_HIDE);
        ShowWindow(Ctl(IDC_TEL_VALUE0 + i), show ? SW_SHOW : SW_HIDE);
    }
    ShowWindow(Ctl(IDC_TEL_HIDDEN), show ? SW_HIDE : SW_SHOW);
}

static void UpdateModeHelp() {
    for (const auto& m : GetForceModes()) {
        if (m.mode == g_settings.mode) SetTextIfChanged(Ctl(IDC_TXT_MODE), m.help);
    }
}

static void PopulateModes() {
    HWND combo = Ctl(IDC_COMBO_MODE);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    const auto& modes = GetForceModes();
    for (size_t i = 0; i < modes.size(); ++i) {
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)modes[i].label);
        if (modes[i].mode == g_settings.mode) SendMessageW(combo, CB_SETCURSEL, i, 0);
    }
    UpdateModeHelp();
}

static void PopulateDevices() {
    HWND combo = Ctl(IDC_COMBO_DEVICE);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    g_deviceComboValues.clear();

    std::vector<ControllerInfo> list = EnumerateControllers(g_guiDI);

    // No wheel in the ini yet, pick the first one with FFB
    if (TrimCopy(g_settings.device).empty()) {
        for (const auto& d : list) {
            if (d.hasFFB) {
                g_settings.device = d.name;
                LogMessage(L"[INFO] No wheel in ffb.ini - selected " + d.name);
                OnSettingsChanged();
                break;
            }
        }
    }

    // The ini can have the name or the index
    int indexSetting = -1;
    {
        std::wstring t = TrimCopy(g_settings.device);
        if (!t.empty() && std::all_of(t.begin(), t.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) indexSetting = _wtoi(t.c_str());
    }

    int sel = -1;
    for (size_t i = 0; i < list.size(); ++i) {
        std::wstring item = list[i].name;
        if (!list[i].hasFFB) item += L"  (no force feedback)";
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)item.c_str());
        g_deviceComboValues.push_back(list[i].name);
        if (sel < 0 && list[i].name == g_settings.device) sel = (int)i;
    }
    if (sel < 0 && indexSetting >= 1 && indexSetting <= (int)list.size()) {
        sel = indexSetting - 1;
        // keep the index in the ini until another wheel is picked
        g_deviceComboValues[sel] = g_settings.device;
    }
    if (sel < 0 && !TrimCopy(g_settings.device).empty()) {
        std::wstring item = g_settings.device + L"  (not connected)";
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)item.c_str());
        g_deviceComboValues.push_back(g_settings.device);
        sel = (int)g_deviceComboValues.size() - 1;
    }
    if (list.empty() && sel < 0) {
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"(no game controllers found)");
        g_deviceComboValues.push_back(L"");
    }
    SendMessageW(combo, CB_SETCURSEL, sel, 0);
}

static void LoadControlsFromSettings() {
    g_suppressEvents = true;

    PopulateModes();
    PopulateDevices();

    for (const auto& d : sliderList) {
        SendMessageW(Ctl(d.sliderId), TBM_SETPOS, TRUE, (std::min)(g_settings.*d.field, d.maxValue));
        UpdateSliderLabel(d);
    }
    for (const auto& c : checkList) {
        SendMessageW(Ctl(c.id), BM_SETCHECK, (g_settings.*c.field) ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    ShowTelemetryPanel(g_settings.telemetry);

    g_suppressEvents = false;
}

// === Build the Window ===

static HWND MakeSlider(int id, int maxValue, int x, int y, int w) {
    HWND tb = Make(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | TBS_BOTTOM | WS_TABSTOP, x, y, w, 30, id);
    SendMessageW(tb, TBM_SETRANGE, TRUE, MAKELPARAM(0, maxValue));
    SendMessageW(tb, TBM_SETTICFREQ, maxValue >= 200 ? 20 : 10, 0);
    SendMessageW(tb, TBM_SETPAGESIZE, 0, 5);
    SendMessageW(tb, TBM_SETLINESIZE, 0, 1);
    return tb;
}

static void MakeBar(int id, bool centered, COLORREF color, int x, int y, int w, int h) {
    Make(L"STATIC", L"", SS_OWNERDRAW, x, y, w, h, id);
    BarState b;
    b.centered = centered;
    b.color = color;
    g_bars[id] = b;
}

// Make the log smaller if the window doesn't fit on the screen
const int logTop = 574;
static int g_logHeight = 150;

static void FitLogToScreen() {
    RECT work = {};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) return;
    int caption = GetSystemMetrics(SM_CYCAPTION) + 2 * GetSystemMetrics(SM_CYFIXEDFRAME) + 8;
    int room = MulDiv(work.bottom - work.top - caption, 96, g_dpi) - logTop - 12;
    g_logHeight = std::clamp(room, 62, 150);
}

static void CreateControls() {
    const int W = 800;
    const int M = 12;
    const int colW = (W - 3 * M) / 2;
    const int L = M; // left column x
    const int R = M + colW + M; // right column x

    // Status strip
    Make(L"STATIC", L"", SS_OWNERDRAW, L, 10, 590, 22, IDC_LED_WHEEL);
    Make(L"STATIC", L"", SS_OWNERDRAW, L, 34, 590, 22, IDC_LED_GAME);
    Make(L"STATIC", L"", SS_OWNERDRAW, L, 58, 590, 22, IDC_LED_FFB);
    Make(L"BUTTON", L"Stop FFB", BS_PUSHBUTTON | WS_TABSTOP, W - M - 170, 16, 170, 56, IDC_BTN_STARTSTOP, g_fontBig);

    // Setup
    int y = 92;
    MakeGroup(L"Setup", L, y, colW, 126);
    MakeLabel(L"Wheel", L + 12, y + 27, 100, 20);
    Make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, L + 112, y + 23, 194, 300, IDC_COMBO_DEVICE);
    Make(L"BUTTON", L"Rescan", BS_PUSHBUTTON | WS_TABSTOP, L + 312, y + 22, 58, 26, IDC_BTN_RESCAN);
    MakeLabel(L"Force mode", L + 12, y + 59, 100, 20);
    Make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, L + 112, y + 55, 258, 300, IDC_COMBO_MODE);
    MakeLabel(L"", L + 112, y + 86, 258, 34, IDC_TXT_MODE);

    // Forces
    y = 226;
    MakeGroup(L"Forces", L, y, colW, 234);
    struct Row {
        int labelId;
        const wchar_t* text;
        bool isCheck;
        int sliderId;
        int valueId;
        int max;
    };
    const Row rows[] = {
        { -1, L"Master force", false, IDC_SLIDER_FORCE, IDC_VALUE_FORCE, maxForceValue },
        { -1, L"Deadzone", false, IDC_SLIDER_DEADZONE, IDC_VALUE_DEADZONE, maxDeadzoneValue },
        { IDC_CHK_CONSTANT, L"Constant force", true, IDC_SLIDER_CONSTANT, IDC_VALUE_CONSTANT, maxConstantScale },
        { -1, L"Braking", false, IDC_SLIDER_BRAKING, IDC_VALUE_BRAKING, maxBrakingScale },
        { IDC_CHK_VIBRATION, L"Kerb vibration", true, IDC_SLIDER_VIBRATION, IDC_VALUE_VIBRATION, maxVibrationScale },
        { IDC_CHK_DAMPER, L"Damper", true, IDC_SLIDER_DAMPER, IDC_VALUE_DAMPER, maxDamperScale },
    };
    int ry = y + 22;
    for (const auto& r : rows) {
        if (r.isCheck) Make(L"BUTTON", r.text, BS_AUTOCHECKBOX | WS_TABSTOP, L + 12, ry + 4, 118, 22, r.labelId);
        else MakeLabel(r.text, L + 12, ry + 6, 118, 20);
        MakeSlider(r.sliderId, r.max, L + 132, ry, 192);
        Make(L"STATIC", L"", SS_RIGHT | SS_NOPREFIX, L + 326, ry + 6, 44, 20, r.valueId);
        ry += 34;
    }

    // Options
    y = 468;
    MakeGroup(L"Options", L, y, colW, 98);
    Make(L"BUTTON", L"Invert direction", BS_AUTOCHECKBOX | WS_TABSTOP, L + 12, y + 22, 170, 22, IDC_CHK_INVERT);
    Make(L"BUTTON", L"Limit update rate", BS_AUTOCHECKBOX | WS_TABSTOP, L + 12, y + 46, 170, 22, IDC_CHK_LIMIT);
    Make(L"BUTTON", L"Spring (legacy)", BS_AUTOCHECKBOX | WS_TABSTOP, L + 12, y + 70, 170, 22, IDC_CHK_SPRING);
    Make(L"BUTTON", L"Show telemetry", BS_AUTOCHECKBOX | WS_TABSTOP, L + 192, y + 22, 180, 22, IDC_CHK_TELEMETRY);
    Make(L"BUTTON", L"Write log file (ffblog.txt)", BS_AUTOCHECKBOX | WS_TABSTOP, L + 192, y + 46, 180, 22, IDC_CHK_LOG);

    // Wheel input
    y = 92;
    MakeGroup(L"Wheel", R, y, colW, 260);
    MakeLabel(L"Steering", R + 12, y + 26, 84, 20);
    MakeBar(IDC_BAR_STEER, true, colorBlue, R + 96, y + 23, 274, 22);
    MakeLabel(L"FFB force", R + 12, y + 54, 84, 20);
    MakeBar(IDC_BAR_FFB, true, colorOrange, R + 96, y + 51, 274, 22);
    for (int i = 0; i < axisRows; ++i) {
        int ay = y + 86 + i * 24;
        MakeLabel(L"", R + 12, ay, 84, 18, IDC_LBL_AXIS0 + i);
        MakeBar(IDC_BAR_AXIS0 + i, false, colorGreen, R + 96, ay, 274, 16);
    }
    MakeLabel(L"Buttons", R + 12, y + 210, 84, 20);
    MakeLabel(L"", R + 96, y + 210, 274, 40, IDC_TXT_BUTTONS);

    // Telemetry
    y = 360;
    MakeGroup(L"Telemetry", R, y, colW, 206);
    const wchar_t* telLabels[telemetryRows] = { L"Speed", L"Steering wheel", L"LF tire lat / long", L"RF tire lat / long", L"Surface LF / RF", L"Physics rate" };
    for (int i = 0; i < telemetryRows; ++i) {
        MakeLabel(telLabels[i], R + 12, y + 28 + i * 28, 120, 20, IDC_TEL_LABEL0 + i);
        MakeLabel(L"-", R + 136, y + 28 + i * 28, 234, 20, IDC_TEL_VALUE0 + i);
    }
    MakeLabel(L"Telemetry display is turned off (Options > Show telemetry).", R + 12, y + 26, 358, 40, IDC_TEL_HIDDEN);

    // Log
    y = logTop;
    MakeGroup(L"Log", L, y, W - 2 * M, g_logHeight);
    HWND log = Make(WC_LISTBOXW, L"", LBS_NOINTEGRALHEIGHT | LBS_NOSEL | WS_VSCROLL | WS_HSCROLL | WS_BORDER,
        L + 12, y + 22, W - 2 * M - 24, g_logHeight - 34, IDC_LOG);
    SendMessageW(log, LB_SETHORIZONTALEXTENT, S(1600), 0);

    // Tooltips
    g_hTooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, g_hMain, nullptr, g_hInst, nullptr);
    SendMessageW(g_hTooltip, TTM_SETMAXTIPWIDTH, 0, S(320));
    SendMessageW(g_hTooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 15000);

    AddTooltip(IDC_COMBO_DEVICE, L"Your wheel, as listed in Windows 'Game Controllers'.\nChanging it reconnects straight away.");
    AddTooltip(IDC_BTN_RESCAN, L"Look for wheels again (use after plugging one in) and reconnect.");
    AddTooltip(IDC_COMBO_MODE, L"How the main force is calculated. You can switch while driving.\n\n"
        L"Classic: the original GP2FFB formula.\n\n"
        L"ICR2 style: adds both front tires together like the Papy app does. Heavier around the center, "
        L"doesn't pull the wrong way over kerbs, and braking uses the real tire force.\n\n"
        L"Modern sim style: sends the steering torque like current sims do. The wheel goes light when the "
        L"front tires reach their limit.");
    AddTooltip(IDC_SLIDER_FORCE, L"Master strength for every effect. PLEASE BE CAREFUL - start low.");
    AddTooltip(IDC_SLIDER_DEADZONE, L"Small forces below this are removed. 0 is off.");
    AddTooltip(IDC_CHK_CONSTANT, L"Main force: the load on the front tires through the wheel.");
    AddTooltip(IDC_SLIDER_CONSTANT, L"Balance of the main force.");
    AddTooltip(IDC_SLIDER_BRAKING, L"How much braking / accelerating changes the force.\nCan go above 100%.");
    AddTooltip(IDC_CHK_VIBRATION, L"Shakes the wheel when any tire is on a kerb.");
    AddTooltip(IDC_SLIDER_VIBRATION, L"Strength of the kerb vibration.");
    AddTooltip(IDC_CHK_DAMPER, L"Adds friction at low speed, fading out up to 120 km/h, to give the wheel weight on the ground.");
    AddTooltip(IDC_SLIDER_DAMPER, L"Strength of the low speed damper.");
    AddTooltip(IDC_CHK_INVERT, L"Tick this if your wheel pulls the wrong way.");
    AddTooltip(IDC_CHK_LIMIT, L"Sends fewer updates to the wheel.\nTry it with older or belt-drive wheels if forces are abrupt or missing.");
    AddTooltip(IDC_CHK_SPRING, L"Centering spring unrelated to physics. Recommended off.");
    AddTooltip(IDC_CHK_TELEMETRY, L"Show speed and physics data in this window.");
    AddTooltip(IDC_CHK_LOG, L"Write messages to ffblog.txt for debugging. Leave off normally.");
    AddTooltip(IDC_BTN_STARTSTOP, L"Pause or resume all forces without closing the app.");
}

// === Update the Window ===

static void RefreshLog() {
    std::vector<std::wstring> lines;
    g_logSeq = GetLogLinesSince(g_logSeq, lines);
    if (lines.empty()) return;

    HWND lb = Ctl(IDC_LOG);
    bool added = false;
    for (const auto& line : lines) {
        if (line.rfind(L"[DEBUG]", 0) == 0 || line.rfind(L"[VIBRATION", 0) == 0) continue; // too many of these
        // Skip repeats
        if (!g_recentLog.empty() && g_recentLog.back() == line) continue;
        if (line.rfind(L"[INFO]", 0) != 0 && std::find(g_recentLog.begin(), g_recentLog.end(), line) != g_recentLog.end()) continue;
        g_recentLog.push_back(line);
        if (g_recentLog.size() > 40) g_recentLog.pop_front();

        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t stamp[16];
        swprintf(stamp, 16, L"%02d:%02d:%02d  ", t.wHour, t.wMinute, t.wSecond);
        SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)(std::wstring(stamp) + line).c_str());
        added = true;
    }
    if (!added) return;
    while (SendMessageW(lb, LB_GETCOUNT, 0, 0) > 500) SendMessageW(lb, LB_DELETESTRING, 0, 0);
    int count = (int)SendMessageW(lb, LB_GETCOUNT, 0, 0);
    SendMessageW(lb, LB_SETTOPINDEX, count - 1, 0);
}

static std::wstring SurfaceName(int s) {
    switch (s) {
    case 0: return L"asphalt";
    case 1: return L"low kerb";
    case 2: return L"high kerb";
    case 3: return L"grass";
    case 4: return L"gravel";
    }
    return L"other";
}

static void RefreshStatus() {
    EngineStatus st = Engine_GetStatus();
    g_uiTick++;

    // Wheel LED
    std::wstring wheelName = st.deviceName.empty() ? g_settings.device : st.deviceName;
    switch (st.deviceState) {
    case DeviceState::Connecting:
        SetLed(IDC_LED_WHEEL, colorAmber, L"Wheel: connecting...");
        break;
    case DeviceState::None:
        SetLed(IDC_LED_WHEEL, colorGrey, L"Wheel: none selected - pick your wheel below");
        break;
    case DeviceState::Connected:
        SetLed(IDC_LED_WHEEL, st.deviceHasFFB ? colorGreen : colorAmber, L"Wheel: " + wheelName + L" - " + st.deviceMessage);
        break;
    case DeviceState::NotFound:
        SetLed(IDC_LED_WHEEL, colorRed, L"Wheel: " + wheelName + L" - " + st.deviceMessage);
        break;
    case DeviceState::Busy:
        SetLed(IDC_LED_WHEEL, colorAmber, L"Wheel: " + wheelName + L" - " + st.deviceMessage);
        break;
    case DeviceState::Error:
        SetLed(IDC_LED_WHEEL, colorRed, L"Wheel: " + wheelName + L" - " + st.deviceMessage);
        break;
    }

    // Game LED
    switch (st.gameState) {
    case GameState::Waiting:
        SetLed(IDC_LED_GAME, colorAmber, L"Game: x86GP2 - waiting for the game to start...");
        break;
    case GameState::WrongVersion:
        SetLed(IDC_LED_GAME, colorRed, L"Game: wrong version of x86GP2 - please update it");
        break;
    case GameState::Menu:
        SetLed(IDC_LED_GAME, colorGreen, L"Game: x86GP2 - connected (in the menus)");
        break;
    case GameState::Paused:
        SetLed(IDC_LED_GAME, colorGreen, L"Game: x86GP2 - connected (paused)");
        break;
    case GameState::Replay:
        SetLed(IDC_LED_GAME, colorGreen, L"Game: x86GP2 - connected (replay)");
        break;
    case GameState::OtherCar:
        SetLed(IDC_LED_GAME, colorGreen, L"Game: x86GP2 - connected (watching another car)");
        break;
    case GameState::Driving:
        SetLed(IDC_LED_GAME, colorGreen, L"Game: x86GP2 - connected, on track");
        break;
    }
    bool gameConnected = st.gameState != GameState::Waiting && st.gameState != GameState::WrongVersion;

    // FFB LED
    bool running = st.constantRunning || st.vibrationRunning || st.damperRunning || st.springRunning;
    if (!st.ffbEnabled) {
        SetLed(IDC_LED_FFB, colorGrey, L"Force feedback: stopped - press Start FFB");
    }
    else if (st.deviceState == DeviceState::Connected && !st.deviceHasFFB) {
        SetLed(IDC_LED_FFB, colorRed, L"Force feedback: this device has no force feedback");
    }
    else if (running) {
        std::wstring which;
        if (st.constantRunning) which += L"constant";
        if (st.damperRunning) which += which.empty() ? L"damper" : L" + damper";
        if (st.springRunning) which += which.empty() ? L"spring" : L" + spring";
        if (st.vibrationRunning) which += which.empty() ? L"kerb" : L" + kerb";
        SetLed(IDC_LED_FFB, colorGreen, L"Force feedback: active (" + which + L")");
    }
    else if (st.deviceState != DeviceState::Connected) {
        SetLed(IDC_LED_FFB, colorAmber, L"Force feedback: waiting for the wheel");
    }
    else if (!gameConnected) {
        SetLed(IDC_LED_FFB, colorAmber, L"Force feedback: ready - starts when the game is found");
    }
    else {
        SetLed(IDC_LED_FFB, colorAmber, L"Force feedback: ready - waiting for you to drive");
    }

    if (g_ffbOn != st.ffbEnabled) g_ffbOn = st.ffbEnabled;
    SetTextIfChanged(Ctl(IDC_BTN_STARTSTOP), g_ffbOn ? L"Stop FFB" : L"Start FFB");

    // Wheel input
    bool in = st.inputValid;
    if (st.axisPresent[0]) {
        double steer = st.axisValue[0] * 2.0 - 1.0;
        int pct = (int)std::lround(steer * 100.0);
        std::wstring text = L"no input";
        if (in) text = (pct > 0 ? L"+" : L"") + std::to_wstring(pct) + L"%";
        SetBar(IDC_BAR_STEER, in, steer, text);
    }
    else {
        SetBar(IDC_BAR_STEER, false, 0.0, L"no steering axis");
    }
    double ffb = st.ffbForce / 10000.0;
    SetBar(IDC_BAR_FFB, running && st.constantRunning, ffb, running && st.constantRunning ? std::to_wstring(st.ffbForce) : L"idle");

    int row = 0;
    for (int a = 1; a < numAxes && row < axisRows; ++a) {
        if (!st.axisPresent[a]) continue;
        SetTextIfChanged(Ctl(IDC_LBL_AXIS0 + row), st.axisName[a]);
        ShowWindow(Ctl(IDC_LBL_AXIS0 + row), SW_SHOW);
        ShowWindow(Ctl(IDC_BAR_AXIS0 + row), SW_SHOW);
        SetBar(IDC_BAR_AXIS0 + row, in, st.axisValue[a], in ? Fmt(L"%.0f%%", st.axisValue[a] * 100.0) : L"");
        row++;
    }
    for (; row < axisRows; ++row) {
        ShowWindow(Ctl(IDC_LBL_AXIS0 + row), SW_HIDE);
        ShowWindow(Ctl(IDC_BAR_AXIS0 + row), SW_HIDE);
    }

    std::wstring buttons;
    if (in) {
        for (int b = 0; b < st.buttonCount && b < 128; ++b) {
            if (st.buttons[b]) buttons += std::to_wstring(b + 1) + L"  ";
        }
        if (buttons.empty()) buttons = st.buttonCount > 0 ? L"(press a button to test)" : L"(no buttons)";
    }
    else {
        buttons = L"-";
    }
    SetTextIfChanged(Ctl(IDC_TXT_BUTTONS), buttons);

    // Telemetry, doesn't need to update every time
    if (g_settings.telemetry && (g_uiTick % 3) == 0) {
        if (gameConnected) {
            SetTextIfChanged(Ctl(IDC_TEL_VALUE0 + 0), Fmt(L"%.0f km/h", st.speedKmh));
            SetTextIfChanged(Ctl(IDC_TEL_VALUE0 + 1), Fmt(L"%.1f\u00B0", st.steeringDeg));
            SetTextIfChanged(Ctl(IDC_TEL_VALUE0 + 2), std::to_wstring((int)st.tireLatLF) + L"  /  " + std::to_wstring((int)st.tireLongLF));
            SetTextIfChanged(Ctl(IDC_TEL_VALUE0 + 3), std::to_wstring((int)st.tireLatRF) + L"  /  " + std::to_wstring((int)st.tireLongRF));
            SetTextIfChanged(Ctl(IDC_TEL_VALUE0 + 4), SurfaceName(st.surfaceLF) + L"  /  " + SurfaceName(st.surfaceRF));
            SetTextIfChanged(Ctl(IDC_TEL_VALUE0 + 5), Fmt(L"%.1f Hz", st.physicsHz));
        }
        else {
            for (int i = 0; i < telemetryRows; ++i) SetTextIfChanged(Ctl(IDC_TEL_VALUE0 + i), L"-");
        }
    }

    RefreshLog();
}

// === Buttons & Events ===

static void OnCommand(int id, int code) {
    if (g_suppressEvents) return;

    switch (id) {
    case IDC_BTN_STARTSTOP:
        if (code == BN_CLICKED) {
            g_ffbOn = !g_ffbOn;
            Engine_SetFFBEnabled(g_ffbOn);
            SetWindowTextW(Ctl(IDC_BTN_STARTSTOP), g_ffbOn ? L"Stop FFB" : L"Start FFB");
        }
        return;

    case IDC_BTN_RESCAN:
        if (code == BN_CLICKED) {
            g_suppressEvents = true;
            PopulateDevices();
            g_suppressEvents = false;
            Engine_UpdateSettings(g_settings);
            Engine_ReconnectDevice();
        }
        return;

    case IDC_COMBO_DEVICE:
        if (code == CBN_SELCHANGE) {
            int sel = (int)SendMessageW(Ctl(id), CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)g_deviceComboValues.size() && !g_deviceComboValues[sel].empty()) {
                g_settings.device = g_deviceComboValues[sel];
                OnSettingsChanged();
            }
        }
        return;

    case IDC_COMBO_MODE:
        if (code == CBN_SELCHANGE) {
            int sel = (int)SendMessageW(Ctl(id), CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)GetForceModes().size()) {
                g_settings.mode = GetForceModes()[sel].mode;
                UpdateModeHelp();
                OnSettingsChanged();
            }
        }
        return;
    }

    for (const auto& c : checkList) {
        if (c.id == id && code == BN_CLICKED) {
            g_settings.*c.field = SendMessageW(Ctl(id), BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (id == IDC_CHK_TELEMETRY) ShowTelemetryPanel(g_settings.telemetry);
            OnSettingsChanged();
            return;
        }
    }
}

static void OnSlider(HWND tb) {
    if (g_suppressEvents) return;
    int id = GetDlgCtrlID(tb);
    for (const auto& d : sliderList) {
        if (d.sliderId != id) continue;
        int pos = (int)SendMessageW(tb, TBM_GETPOS, 0, 0);
        if (g_settings.*d.field != pos) {
            g_settings.*d.field = pos;
            UpdateSliderLabel(d);
            OnSettingsChanged();
        }
        return;
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g_hMain = hwnd;
        CreateControls();
        LoadControlsFromSettings();
        return 0;

    case WM_COMMAND:
        OnCommand(LOWORD(wParam), HIWORD(wParam));
        return 0;

    case WM_HSCROLL:
        if (lParam) OnSlider((HWND)lParam);
        return 0;

    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT* di = (const DRAWITEMSTRUCT*)lParam;
        auto bar = g_bars.find((int)di->CtlID);
        if (bar != g_bars.end()) { DrawBar(di, bar->second); return TRUE; }
        auto led = g_leds.find((int)di->CtlID);
        if (led != g_leds.end()) { DrawLed(di, led->second); return TRUE; }
        LedState empty;
        if (di->CtlID == IDC_LED_WHEEL || di->CtlID == IDC_LED_GAME || di->CtlID == IDC_LED_FFB) { DrawLed(di, empty); return TRUE; }
        break;
    }

    case WM_TIMER:
        if (wParam == TIMER_UI) RefreshStatus();
        else if (wParam == TIMER_SAVE) SaveNow();
        return 0;

    case WM_CLOSE:
        KillTimer(hwnd, TIMER_UI);
        SaveNow();
        Engine_Shutdown();
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void CreateFonts() {
    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    LOGFONTW lf = {};
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        lf = ncm.lfMessageFont;
    }
    else {
        lf.lfHeight = -MulDiv(9, g_dpi, 72);
        wcscpy_s(lf.lfFaceName, L"Tahoma");
    }
    g_font = CreateFontIndirectW(&lf);
    LOGFONTW bold = lf;
    bold.lfWeight = FW_BOLD;
    g_fontBold = CreateFontIndirectW(&bold);
    LOGFONTW big = bold;
    big.lfHeight = lf.lfHeight * 3 / 2;
    g_fontBig = CreateFontIndirectW(&big);
}

static void EnableDpiAwareness() {
    // Keeps text sharp on high DPI screens
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return;
    typedef BOOL(WINAPI * SetAwareFn)();
    SetAwareFn fn = (SetAwareFn)(void*)GetProcAddress(user32, "SetProcessDPIAware");
    if (fn) fn();
}


// Where it all happens
int RunGui(HINSTANCE hInstance, int nCmdShow) {
    g_hInst = hInstance;

    EnableDpiAwareness();
    {
        HDC screen = GetDC(nullptr);
        g_dpi = GetDeviceCaps(screen, LOGPIXELSY);
        ReleaseDC(nullptr, screen);
        if (g_dpi <= 0) g_dpi = 96;
    }

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);
    CreateFonts();
    FitLogToScreen();

    // Load settings
    g_iniPath = ResolveSettingsPath();
    g_iniFound = LoadSettingsFile(g_iniPath, g_settings);
    {
        size_t slash = g_iniPath.find_last_of(L"\\/");
        if (slash != std::wstring::npos) SetCurrentDirectoryW(g_iniPath.substr(0, slash).c_str());
    }
    // Turn on the log file before we log anything
    enableLogFile = g_settings.log;
    if (g_settings.log) std::wofstream clearLog("ffblog.txt", std::ios::trunc);

    LogMessage(g_iniFound ? L"[INFO] Loaded settings from " + g_iniPath
                          : L"[WARNING] ffb.ini not found - using defaults, it will be created at " + g_iniPath);

    DirectInput8Create(hInstance, DIRECTINPUT_VERSION, IID_IDirectInput8, (VOID**)&g_guiDI, nullptr);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = windowClass;
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.hIconSm = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, S(800), S(logTop + g_logHeight + 12) };
    AdjustWindowRect(&rc, style, FALSE);

    HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, windowClass, windowTitle, style,
        CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) {
        MessageBoxW(nullptr, L"Could not create the settings window.", windowTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // Start FFB, DirectInput needs our window
    Engine_Start(hwnd, g_settings);
    if (g_dirty) SetTimer(hwnd, TIMER_SAVE, 700, nullptr);
    SetTimer(hwnd, TIMER_UI, 33, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (g_guiDI) g_guiDI->Release();
    if (g_font) DeleteObject(g_font);
    if (g_fontBold) DeleteObject(g_fontBold);
    if (g_fontBig) DeleteObject(g_fontBig);
    return (int)msg.wParam;
}
