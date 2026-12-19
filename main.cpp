// FFB for Grand Prix II x86 version
// I don't know what I am doing!


// File: main.cpp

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

// How it starts:
//   GP2FFB.exe              -> settings window (GUI)
//   GP2FFB.exe --console    -> the classic console display, same as before
//
// The force feedback loop itself lives in engine.cpp and the window in gui.cpp


// === Standard Library Includes ===
#include <cstdio>
#include <iostream>
#include <iomanip>
#include <thread>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <deque>
#include <fstream>
#include <unordered_set>
#include <vector>
#include <string>
#include <sstream>

// === Windows & DirectInput ===
#include <windows.h>
#include <shellapi.h>
#include <dinput.h>

// === Project Includes ===
#include "ffb_setup.h"
#include "settings.h"
#include "engine.h"
#include "gui.h"

// Global timing buffers
LARGE_INTEGER start, end, frequency;
double printTime = 0.0;

#define PRINT_INTERVAL 66.68     // log timing ~15fps

double getPerformanceCounterTime() {
    QueryPerformanceCounter(&end);
    return (double)(end.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart;
}

// Global log buffer
std::mutex logMutex;
std::deque<std::wstring> logLines;
const size_t maxLogLines = 1000;  // Show last 1000 log lines
uint64_t logSequence = 0;         // total lines ever logged, lets the GUI fetch only new ones

// Check Admin rights
bool IsRunningAsAdmin() {
    BOOL isAdmin = FALSE;
    PSID administratorsGroup = NULL;

    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &administratorsGroup)) {

        CheckTokenMembership(NULL, administratorsGroup, &isAdmin);
        FreeSid(administratorsGroup);
    }

    return isAdmin == TRUE;
}

void RestartAsAdmin(const wchar_t* args) {
    // Get the current executable path
    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(NULL, exePath, MAX_PATH);

    // Use ShellExecuteW to restart with "runas" (admin prompt)
    HINSTANCE result = ShellExecuteW(
        NULL,                    // Parent window
        L"runas",               // Operation (request admin)
        exePath,                // Program to run
        args,                   // Command line arguments
        NULL,                   // Working directory
        SW_SHOWNORMAL           // Show window normally
    );

    // Check if the restart was successful
    if ((intptr_t)result > 32) {
        // Success - the new admin instance is starting, exit this one
        exit(0);
    }
}

// Console drawing stuff
// little function to help with display refreshing
// moves cursor to top without refreshing the screen

void SetConsoleWindowSize() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == INVALID_HANDLE_VALUE) {
        LogMessage(L"[ERROR] Failed to get console handle");
        return;
    }

    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (!GetConsoleScreenBufferInfo(hOut, &csbi)) {
        LogMessage(L"[ERROR] Failed to get console buffer info");
        return;
    }

    COORD bufferSize = { 120, 200 };           // scrollable size
    if (!SetConsoleScreenBufferSize(hOut, bufferSize)) {
        LogMessage(L"[WARNING] Failed to set console buffer size");
    }

    SMALL_RECT windowSize = { 0, 0, 119, 40 };  // window size (note: 119, not 120)
    if (!SetConsoleWindowInfo(hOut, TRUE, &windowSize)) {
        LogMessage(L"[WARNING] Failed to set console window size");
    }
    else {
        LogMessage(L"[INFO] Console window size set successfully");
    }
}

// Prevent lockup if window is clicked
void DisableConsoleQuickEdit() {
    HANDLE hInput = GetStdHandle(STD_INPUT_HANDLE);
    if (hInput == INVALID_HANDLE_VALUE) {
        LogMessage(L"[ERROR] Failed to get input handle");
        return;
    }

    DWORD mode;
    if (!GetConsoleMode(hInput, &mode)) { 
        LogMessage(L"[ERROR] Failed to get console mode");
        return;
    }

 
    mode &= ~(ENABLE_QUICK_EDIT_MODE | ENABLE_INSERT_MODE);
    mode |= ENABLE_EXTENDED_FLAGS;

    if (!SetConsoleMode(hInput, mode)) { 
        LogMessage(L"[ERROR] Failed to set console mode");
    }
    else {
        LogMessage(L"[INFO] Console Quick Edit Mode disabled");
    }
}

void MoveCursorToTop() {
    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    COORD topLeft = { 0, 0 };
    SetConsoleCursorPosition(hConsole, topLeft);
}

void MoveCursorToLine(short lineNumber) {
    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    COORD pos = { 0, lineNumber };
    SetConsoleCursorPosition(hConsole, pos);
}

void HideConsoleCursor() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == INVALID_HANDLE_VALUE) {
        LogMessage(L"[ERROR] Failed to get console handle for cursor");
        return;
    }

    CONSOLE_CURSOR_INFO cursorInfo;
    if (!GetConsoleCursorInfo(hOut, &cursorInfo)) {
        LogMessage(L"[ERROR] Failed to get cursor info");
        return;
    }

    cursorInfo.bVisible = FALSE;
    if (!SetConsoleCursorInfo(hOut, &cursorInfo)) {
        LogMessage(L"[ERROR] Failed to hide cursor");
    }
    else {
        LogMessage(L"[INFO] Cursor hidden successfully");
    }
}

// New display

void DisplayTelemetry(const TelemetryDisplayData& displayData, double masterForceValue) {
    // Move cursor to top and set up formatting
    MoveCursorToTop();
    std::cout << std::fixed << std::setprecision(2);
    std::wcout << std::fixed << std::setprecision(2);  // Also set for wide cout

    // Define console width
    const size_t CONSOLE_WIDTH = 80;

    // Helper lambda to pad lines
    auto padLine = [CONSOLE_WIDTH](const std::wstring& text) {
        std::wstring padded = text;
        if (padded.length() < CONSOLE_WIDTH) {
            padded.append(CONSOLE_WIDTH - padded.length(), L' ');
        }
        else if (padded.length() > CONSOLE_WIDTH) {
            padded = padded.substr(0, CONSOLE_WIDTH);  // Truncate if too long
        }
        return padded;
        };

    // Header section
    std::wcout << padLine(L"GP2 FFB Program Version 0.5.0 BETA") << L"\n";
    std::wcout << padLine(L"") << L"\n";
    std::wcout << padLine(L"Connected Device: " + targetDeviceName) << L"\n";
    std::wcout << padLine(L"Game: " + targetGameVersion) << L"\n";

    std::wostringstream ss;
    ss << std::fixed << std::setprecision(2);  // Set formatting for stringstream too
    ss << L"Master Force Scale: " << masterForceValue << L"%   Force Mode: " << targetForceMode;
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";  // Empty line

    if (!enableTelemetryDisplay) return;

    // Raw data section
    std::wcout << padLine(L"      == Raw Data ==") << L"\n";
    std::wcout << padLine(L"") << L"\n";

    /*
    // GP2 Program States
    ss.str(L""); ss.clear();
    ss << L"In Race: " << std::setw(10) << displayData.gp2_isInRace;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Is Player: " << std::setw(10) << displayData.gp2_isPlayer;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Is Paused: " << std::setw(10) << displayData.gp2_isPaused;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Is Replay: " << std::setw(10) << displayData.gp2_isReplay;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"x86 Menu: " << std::setw(10) << displayData.gp2_isX86MenuOn;
    std::wcout << padLine(ss.str()) << L"\n";
    */

    std::wcout << padLine(L"") << L"\n";  // Empty line


   // ss.str(L""); ss.clear();
   // ss << L"Device Name: " << std::setw(10) << displayData.gp2_deviceID;
   // std::wcout << padLine(ss.str()) << L"\n";


    ss.str(L""); ss.clear();
    ss << L"Speed: " << std::setw(8) << displayData.gp2_speedKmh << L" kph";
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Steering Wheel Angle: " << std::setw(10) << displayData.gp2_stWheelAngle;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Tyre Turn Angle: " << std::setw(10) << displayData.gp2_tyreTurnAngle;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Slip Angle Front: " << std::setw(10) << displayData.gp2_slipAngleFront;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Slip Angle Rear: " << std::setw(10) << displayData.gp2_slipAngleRear;
    std::wcout << padLine(ss.str()) << L"\n";


    std::wcout << padLine(L"") << L"\n";  // Empty line

    // Tire loads section
    std::wcout << padLine(L"      == Tire/Suspension Data ==") << L"\n";
    std::wcout << padLine(L"") << L"\n";
    std::wcout << padLine(L"      Left Front      Right Front") << L"\n";


    //Raw Forces
    /*
    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Mag Lat: " << static_cast<int>(displayData.gp2_magLat_lf) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_magLat_rf);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Mag Long: " << static_cast<int>(displayData.gp2_magLong_lf) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_magLong_rf);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";
    */

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Mag Lat: " << static_cast<int>(displayData.vd_frontLeftForce_N) << L"           " << std::setw(10) << static_cast<int>(displayData.vd_frontRightForce_N);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Mag Long: " << static_cast<int>(displayData.vd_frontLeftRealLong_N) << L"           " << std::setw(10) << static_cast<int>(displayData.vd_frontRightRealLong_N);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Slip: " << static_cast<int>(displayData.vd_frontLeftLong_N) << L"           " << std::setw(10) << static_cast<int>(displayData.vd_frontRightLong_N);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Surface: " << static_cast<int>(displayData.gp2_surfaceType_lf) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_surfaceType_rf);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";
    /*
    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Ride Height: " << static_cast<int>(std::abs(displayData.gp2_rideHeights_lf)) << L"           " << std::setw(10) << static_cast<int>(std::abs(displayData.gp2_rideHeights_rf));
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Wheel Spin: " << static_cast<int>(displayData.gp2_wheelSpin_13C_lf) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_wheelSpin_13C_rf);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Not on Damper: " << static_cast<int>(displayData.gp2_notOnDamper_lf) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_notOnDamper_rf);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Calc 248: " << static_cast<int>(displayData.gp2_calc_248_lf) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_calc_248_rf);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Wheel 2AC: " << static_cast<int>(displayData.gp2_wheel_2AC_lf) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_wheel_2AC_rf);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    */

    //ss.str(L""); ss.clear();
    //ss << std::setw(10) << L"latN: " << static_cast<int16_t>(displayData.vd_frontLeftForce_N) << L"           " << std::setw(10) << static_cast<int16_t>(displayData.vd_frontRightForce_N);
    //std::wcout << padLine(ss.str()) << L"\n";
    //std::wcout << padLine(L"") << L"\n";
  
   // std::wcout << padLine(L"      Left Rear      Right Rear") << L"\n";
    //ss.str(L""); ss.clear();
    //ss << std::setw(10) << displayData.tireload_lr << L"           " << std::setw(10) << displayData.tireload_rr;
    //std::wcout << padLine(ss.str()) << L"\n";
    //std::wcout << padLine(L"") << L"\n";



    //ss.str(L""); ss.clear();
    //ss << std::setw(10) << L"Surface: " << static_cast<int>(displayData.gp2_surfaceType_lr) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_surfaceType_rr);
    //std::wcout << padLine(ss.str()) << L"\n";
    //std::wcout << padLine(L"") << L"\n";
  /*
    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Ride Height: " << static_cast<int>(displayData.gp2_rideHeights_lr) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_rideHeights_rr);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Wheel Spin: " << static_cast<int>(displayData.gp2_wheelSpin_13C_lr) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_wheelSpin_13C_rr);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Not on Damper: " << static_cast<int>(displayData.gp2_notOnDamper_lr) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_notOnDamper_rr);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Calc 248: " << static_cast<int>(displayData.gp2_calc_248_lr) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_calc_248_rr);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << L"Wheel 2AC: " << static_cast<int>(displayData.gp2_wheel_2AC_lr) << L"           " << std::setw(10) << static_cast<int>(displayData.gp2_wheel_2AC_rr);
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";
*/

    // Vehicle Dynamics section
    std::wcout << padLine(L"      == Vehicle Dynamics ==") << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Lateral G: " << std::setw(8) << displayData.vd_lateralG << L" G";
    std::wcout << padLine(ss.str()) << L"\n";

    //ss.str(L""); ss.clear();
    //ss << L"Yaw Rate: " << std::setw(8) << displayData.vd_yaw << L" deg/s²";
    //std::wcout << padLine(ss.str()) << L"\n";

    //ss.str(L""); ss.clear();
    //ss << L"Longi Force: " << std::setw(8) << displayData.long_force << L"";
    //std::wcout << padLine(ss.str()) << L"\n";

    //ss.str(L""); ss.clear();
    //ss << L"Direction Value: " << displayData.vd_directionVal;
    //std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Front Force Calc: " << std::setw(10) << g_currentFrontLoad;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Force Magnitude: " << g_currentFFBForce;
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    /*
    // Tire Forces
    std::wcout << padLine(L"      == Decoded Tire Forces ==") << L"\n";
    std::wcout << padLine(L"") << L"\n";
    std::wcout << padLine(L"Front Left      Front Right") << L"\n";

    ss.str(L""); ss.clear();
    ss << std::setw(10) << displayData.vd_force_lf << L"           " << std::setw(10) << displayData.vd_force_rf;
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    std::wcout << padLine(L"Rear Left       Rear Right") << L"\n";
    ss.str(L""); ss.clear();
    ss << std::setw(10) << displayData.vd_force_lr << L"           " << std::setw(10) << displayData.vd_force_rr;
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Front Total: " << std::setw(8) << displayData.vd_frontLateralForce << L"   Rear Total: " << std::setw(8) << displayData.vd_rearLateralForce;
    std::wcout << padLine(ss.str()) << L"\n";

    ss.str(L""); ss.clear();
    ss << L"Total Force: " << std::setw(8) << displayData.vd_totalLateralForce << L"   Yaw Moment: " << std::setw(8) << displayData.vd_yawMoment;
    std::wcout << padLine(ss.str()) << L"\n";
    std::wcout << padLine(L"") << L"\n";

    /*
    */
    

    //ss.str(L""); ss.clear();
    //ss << L"Force Magnitude: " << displayData.forceMagnitude;
    //std::wcout << padLine(ss.str()) << L"\n";

    std::wcout << padLine(L"----------------------------------------") << L"\n";
    std::wcout << padLine(L"Log:") << L"\n";
}

// Logging stuff - Keeps messages for future debugging!
// Write to ffblog.txt
void LogMessage(const std::wstring& msg) {
    std::lock_guard<std::mutex> lock(logMutex);

    // Add to in-memory deque for the GUI / console display
    logLines.push_back(msg);
    if (logLines.size() > maxLogLines)
        logLines.pop_front();
    logSequence++;

    // Append to ffblog.txt
    if (enableLogFile) {
        std::wofstream logFile("ffblog.txt", std::ios::app);
        if (logFile.is_open()) {
            logFile << msg << std::endl;
        }
    }
}

uint64_t GetLogLinesSince(uint64_t since, std::vector<std::wstring>& out) {
    std::lock_guard<std::mutex> lock(logMutex);
    uint64_t newCount = logSequence - since;
    size_t take = (size_t)(std::min<uint64_t>)(newCount, logLines.size());
    for (size_t i = logLines.size() - take; i < logLines.size(); ++i) {
        out.push_back(logLines[i]);
    }
    return logSequence;
}

// ===========================================================================
// Classic console mode (GP2FFB.exe --console)
// ===========================================================================

static BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
    // Closing the console window - let go of the wheel cleanly
    Engine_Shutdown();
    return FALSE;
}

static void AttachConsoleStreams() {
    // The exe is a windowed app now, so make our own console window like before
    AllocConsole();
    FILE* f = nullptr;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
    freopen_s(&f, "CONIN$", "r", stdin);
    std::ios::sync_with_stdio(true);
    std::wcout.clear();
    std::cout.clear();
    std::wcerr.clear();
    std::wcin.clear();
    std::cin.clear();
    SetConsoleTitleW(L"GP2 FFB");
}

static void WaitForKey() {
    std::wcout << L"Press any key to exit..." << std::endl;
    std::cin.get();
}

static int RunConsoleMode() {
    AttachConsoleStreams();

    if (!IsRunningAsAdmin()) {
        std::wcout << L"===============================================" << std::endl;
        std::wcout << L"    GP2 FFB Program - Admin Rights Required" << std::endl;
        std::wcout << L"===============================================" << std::endl;
        std::wcout << L"" << std::endl;
        std::wcout << L"This program requires administrator privileges to:" << std::endl;
        std::wcout << L"  - Access DirectInput force feedback devices" << std::endl;
        std::wcout << L"  - Control console display properly" << std::endl;
        std::wcout << L"  - Ensure reliable wheel communication" << std::endl;
        std::wcout << L"" << std::endl;
        std::wcout << L"Would you like to restart as administrator? (y/n): ";

        wchar_t response;
        std::wcin >> response;

        if (response == L'y' || response == L'Y') {
            RestartAsAdmin(L"--console");
            // If we get here, the restart failed
            std::wcout << L"[ERROR] Failed to restart as administrator." << std::endl;
            std::wcout << L"[ERROR] Please right-click the program and select 'Run as administrator'" << std::endl;
            WaitForKey();
            return 1;
        }
        else {
            std::wcout << L"" << std::endl;
            std::wcout << L"Cannot continue without administrator privileges." << std::endl;
            std::wcout << L"Please restart the program as administrator." << std::endl;
            std::wcin.ignore();
            WaitForKey();
            return 1;
        }
    }

    SetConsoleWindowSize();
    HideConsoleCursor();
    DisableConsoleQuickEdit();

    //timing
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);

    // Load FFB configuration file "ffb.ini"
    FFBSettings settings;
    std::wstring iniPath = ResolveSettingsPath();
    if (!LoadSettingsFile(iniPath, settings) || TrimCopy(settings.device).empty()) {
        LogMessage(L"[ERROR] Failed to load FFB settings from ffb.ini");
        LogMessage(L"[ERROR] Make sure ffb.ini exists and has proper format");

        // SHOW ERROR ON CONSOLE immediately
        std::wcout << L"[ERROR] Failed to load FFB settings from ffb.ini" << std::endl;
        std::wcout << L"[ERROR] Make sure ffb.ini exists and has proper format" << std::endl;
        WaitForKey();
        return 1;
    }

    // Start a fresh ffblog.txt if logging is turned on
    enableLogFile = settings.log;
    if (settings.log) std::wofstream clearLog("ffblog.txt", std::ios::trunc);

    LogMessage(L"[INFO] Successfully loaded FFB settings");
    LogMessage(L"[INFO] Target device: " + settings.device);

    // Start the force feedback engine (it opens the wheel on its own thread)
    Engine_Start(GetConsoleWindow(), settings);
    SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

    DeviceState ds = Engine_WaitForDevice(15000);
    if (ds != DeviceState::Connected && ds != DeviceState::Busy) {
        EngineStatus st = Engine_GetStatus();

        // SHOW ERROR ON CONSOLE immediately
        std::wcout << L"[ERROR] Could not use controller: " << settings.device << std::endl;
        std::wcout << L"[ERROR] " << st.deviceMessage << std::endl;

        // Show available devices on console too
        ShowAvailableDevicesOnConsole();

        std::wcout << L"[ERROR] Check your ffb.ini file - device name must match exactly" << std::endl;
        Engine_Shutdown();
        WaitForKey();
        return 1;
    }

    // This is to control the max % for any of the FFB effects as specified in the ffb.ini
    double masterForceValue = settings.force;

    // Now that we're doing everything we can display stuff!
    while (true) {
        double currentTime = getPerformanceCounterTime();

        if (currentTime >= printTime) {
            // make sure we stay at most recent display update
            MoveCursorToLine(0);

            // resizing the window brings the cursor back, so keep hiding it
            CONSOLE_CURSOR_INFO ci = { 1, FALSE };
            SetConsoleCursorInfo(GetStdHandle(STD_OUTPUT_HANDLE), &ci);

            //Trigger display
            {
                std::lock_guard<std::mutex> lock(displayMutex);
                DisplayTelemetry(displayData, masterForceValue);
            }

            //Print log data
            {
                std::lock_guard<std::mutex> lock(logMutex);
                size_t maxDisplayLines = 1; //how many lines to display
                std::vector<std::wstring> recentUniqueLines;
                std::unordered_set<std::wstring> seen;

                // Go backward to find most recent unique messages
                for (auto it = logLines.rbegin(); it != logLines.rend() && recentUniqueLines.size() < maxDisplayLines; ++it) {
                    if (seen.insert(*it).second) {
                        recentUniqueLines.push_back(*it);
                    }
                }

                // Reverse to show most recent at bottom
                std::reverse(recentUniqueLines.begin(), recentUniqueLines.end());

                for (const auto& line : recentUniqueLines) {
                    std::wstring padded = line;
                    padded.resize(80, L' ');  // pad to 80 characters to clear old line leftovers
                    std::wcout << padded << L"\n";
                }
            }
            printTime = currentTime + PRINT_INTERVAL;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return 0;
}

// ===========================================================================
// Where it all happens
// ===========================================================================

static bool HasArg(const wchar_t* cmdLine, const wchar_t* arg) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    for (int i = 1; argv && i < argc; ++i) {
        std::wstring a = ToLowerCopy(argv[i]);
        while (!a.empty() && (a[0] == L'-' || a[0] == L'/')) a.erase(0, 1);
        if (a == arg) found = true;
    }
    if (argv) LocalFree(argv);
    return found;
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow) {

    HMODULE vcruntime = LoadLibrary(L"vcruntime140.dll");
    if (!vcruntime) {
        MessageBox(NULL,
            L"This application requires Visual C++ Redistributable 2015-2022.\n\n"
            L"Please download it from Microsoft's website or check the included installer.",
            L"Missing Runtime", MB_OK | MB_ICONERROR);
        return 1;
    }
    FreeLibrary(vcruntime);

    if (HasArg(lpCmdLine, L"console")) {
        return RunConsoleMode();
    }

    if (!IsRunningAsAdmin()) {
        int r = MessageBoxW(NULL,
            L"GP2 FFB needs administrator rights to read the game's memory "
            L"and to take control of your wheel.\n\n"
            L"Restart as administrator now?",
            L"GP2 FFB", MB_YESNO | MB_ICONINFORMATION);
        if (r == IDYES) {
            RestartAsAdmin(lpCmdLine);
            MessageBoxW(NULL,
                L"Could not restart as administrator.\n\nPlease right-click the program and select 'Run as administrator'.",
                L"GP2 FFB", MB_OK | MB_ICONWARNING);
        }
        // Carry on anyway - the window still works, the game connection may not
    }

    return RunGui(hInstance, nCmdShow);
}
