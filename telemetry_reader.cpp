// telemetry_reader.cpp
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include "telemetry_reader.h"
#include "ffb_setup.h"
#include "cmath"

// surfaceType has its own order
#define FRONT_LEFT 1 // 0
#define FRONT_RIGHT 3 // 1
#define REAR_LEFT 0 // 2
#define REAR_RIGHT 2 // 3

// all the other [4] arrays (suspensionTravel, rideHeights, wheelSpin_13C ...) go FL, FR, RL, RR
#define WHEEL_FL 0
#define WHEEL_FR 1
#define WHEEL_RL 2
#define WHEEL_RR 3

#define SURFACE_ASPHALT 0
#define SURFACE_LOW_CURB 1
#define SURFACE_HIGH_CURB 2
#define SURFACE_GRASS 3
#define SURFACE_GRAVEL 4

#define WD_FRONT_LEFT (2 * 512) // 2 
#define WD_FRONT_RIGHT (3 * 512) // 3
#define WD_REAR_LEFT (0 * 512) // 0
#define WD_REAR_RIGHT (1 * 512) // 1 

// What's inside each 512 byte wheel block (all ints, forces are in 1/256 lbf)
#define WD_FORCE_LAT 52     // sideways force of the tire, + in a right turn
#define WD_FORCE_LONG 60    // braking / accelerating force of the tire, braking is negative
#define WD_SLIP_RATIO 380   // how much the tire is sliding in total, always positive. Not a force!
#define WD_FLAGS 46         // (byte) 0x80 is set when the tire is past its peak and sliding
#define WD_FORCE_TOTAL 224  // sideways and braking force together
// These three make up the most force the tire could make right now, see readPeakForce
#define WD_PEAK 432         // from the load on the tire (Pacejka "D", times 64)
#define WD_SURFACE_GRIP 232 // 16384 = normal grip, less on grass etc
#define WD_TIRE_GRIP 472    // 16384 = normal grip
// Others which could be useful one day:
//   48 slip angle (65536 = 360 degrees), 452 vertical load, 45 (byte) surface under this wheel

#define INT_SIZE 32
#define SHORT_SIZE 16
#define BYTE_SIZE 8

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



typedef struct {
    int structSize;

    int  deviceID; // just the enumerated ID, not the GUID
    wchar_t deviceName[260];

    bool isInRace; // to not apply anything when not in a race, there could be bogus data left in memory
    bool isPaused;
    bool isReplay;
    bool isX86GP2MenuOn;
    bool isPlayer; // to not have any FBB when the POV is not the player

    float fps;

    // these are in real world units
    float speedKmh;

    float stWheelAngle;
    float tyreTurnAngle;

    float slipAngleFront;
    float slipAngleRear;

    int surfaceType[4];

    // i don't know the scaling or the unit for these
    int suspensionTravel[4]; // could this indirectly tell the tyre load?
    int rideHeights[4]; // this could be more in world space than in relation to the car because it goes very high when you get lifted in the box
    int wheelSpin_13C[4]; // this is the rotation of the wheels
    int notOnDamper[4]; // someone else named it like this, i don't know what he meant by not on damper
    int calc_248[4]; // the load on each wheel (follows the vertical load in wheelsData almost exactly)
    int wheel_2AC[4]; // no clue

    unsigned char wheelsData[2048];
} SharedMemory;

static HANDLE hmap = NULL;
static const SharedMemory* p = nullptr;
static bool initialized = false;
static DWORD openedAt = 0;
static bool saidWaiting = false;
static bool saidFound = false;

int readWheelData(const unsigned char* wheelsData, int dataStartOffset, int offsetIntoData) {
    return *reinterpret_cast<const int*>(&wheelsData[dataStartOffset + offsetIntoData]);
}

// The most force a tire could make right now. The game works out its tire force as a sine of this,
// so total force / peak force is exactly how much of the grip is used
static float readPeakForce(const BYTE* data, int wheel) {
    double peak = readWheelData(data, wheel, WD_PEAK) / 64.0;
    return static_cast<float>(peak * (readWheelData(data, wheel, WD_SURFACE_GRIP) / 16384.0)
        * (readWheelData(data, wheel, WD_TIRE_GRIP) / 16384.0));
}

static void CloseGameMemory() {
    if (p) UnmapViewOfFile(p);
    if (hmap) CloseHandle(hmap);
    p = nullptr;
    hmap = NULL;
    initialized = false;
}

static bool OpenGameMemory() {
    hmap = OpenFileMappingA(FILE_MAP_READ, FALSE, "Local\\x86GP2FFB");
    if (!hmap) return false;

    p = (const SharedMemory*)MapViewOfFile(hmap, FILE_MAP_READ, 0, 0, 0);
    if (!p) {
        CloseGameMemory();
        return false;
    }
    initialized = true;
    openedAt = GetTickCount();
    return true;
}

bool IsTelemetryConnected() { return initialized; }

void ResetTelemetryConnection() {
    CloseGameMemory();
    saidWaiting = saidFound = false;
}

// === Main ===

bool ReadTelemetryData(RawTelemetry& out) {

    // Our own handle keeps this memory alive after the game has closed, which would leave the
    // last force stuck on the wheel. So once a second let go and check the game still has it.
    if (initialized && GetTickCount() - openedAt > 1000) CloseGameMemory();

    if (!initialized && !OpenGameMemory()) {
        if (!saidWaiting) {
            LogMessage(saidFound ? L"[INFO] x86GP2 was closed - waiting for it to start again"
                                 : L"[INFO] Waiting for x86GP2 to start");
            saidWaiting = true;
            saidFound = false;
        }
        return false;
    }
    if (!saidFound) {
        LogMessage(L"[INFO] x86GP2 found");
        saidFound = true;
        saidWaiting = false;
    }

    out.gp2_structSize = p->structSize;
    
    out.gp2_isInRace = p->isInRace;
    out.gp2_isPlayer = p->isPlayer;
    out.gp2_isPaused = p->isPaused;
    out.gp2_isReplay = p->isReplay;
    out.gp2_isX86MenuOn = p->isX86GP2MenuOn;
    out.gp2_deviceID = p->deviceID;


    out.gp2_speedKmh = p->speedKmh;
    out.gp2_stWheelAngle = p->stWheelAngle;
    out.gp2_tyreTurnAngle = p->tyreTurnAngle;
    out.gp2_slipAngleFront = p->slipAngleFront;
    out.gp2_slipAngleRear = p->slipAngleRear;
    out.gp2_physicsHz = p->fps;

    out.gp2_magLat_lf = static_cast<float>(readWheelData(p->wheelsData, WD_FRONT_LEFT, WD_FORCE_LAT));
    out.gp2_magLat_rf = static_cast<float>(readWheelData(p->wheelsData, WD_FRONT_RIGHT, WD_FORCE_LAT));

    out.gp2_magLong_lf = static_cast<float>(readWheelData(p->wheelsData, WD_FRONT_LEFT, WD_SLIP_RATIO));
    out.gp2_magLong_rf = static_cast<float>(readWheelData(p->wheelsData, WD_FRONT_RIGHT, WD_SLIP_RATIO));

    out.gp2_forceLong_lf = static_cast<float>(readWheelData(p->wheelsData, WD_FRONT_LEFT, WD_FORCE_LONG));
    out.gp2_forceLong_rf = static_cast<float>(readWheelData(p->wheelsData, WD_FRONT_RIGHT, WD_FORCE_LONG));

    out.gp2_forceTotal_lf = static_cast<float>(readWheelData(p->wheelsData, WD_FRONT_LEFT, WD_FORCE_TOTAL));
    out.gp2_forceTotal_rf = static_cast<float>(readWheelData(p->wheelsData, WD_FRONT_RIGHT, WD_FORCE_TOTAL));
    out.gp2_forcePeak_lf = readPeakForce(p->wheelsData, WD_FRONT_LEFT);
    out.gp2_forcePeak_rf = readPeakForce(p->wheelsData, WD_FRONT_RIGHT);
    out.gp2_pastPeak_lf = (p->wheelsData[WD_FRONT_LEFT + WD_FLAGS] & 0x80) != 0;
    out.gp2_pastPeak_rf = (p->wheelsData[WD_FRONT_RIGHT + WD_FLAGS] & 0x80) != 0;

    out.gp2_surfaceType_lf = p->surfaceType[FRONT_LEFT];
    out.gp2_surfaceType_rf = p->surfaceType[FRONT_RIGHT];
    out.gp2_surfaceType_lr = p->surfaceType[REAR_LEFT];
    out.gp2_surfaceType_rr = p->surfaceType[REAR_RIGHT];

    out.gp2_rideHeights_lf = p->rideHeights[WHEEL_FL];
    out.gp2_rideHeights_rf = p->rideHeights[WHEEL_FR];
    out.gp2_rideHeights_lr = p->rideHeights[WHEEL_RL];
    out.gp2_rideHeights_rr = p->rideHeights[WHEEL_RR];

    out.gp2_wheelSpin_13C_lf = p->wheelSpin_13C[WHEEL_FL];
    out.gp2_wheelSpin_13C_rf = p->wheelSpin_13C[WHEEL_FR];
    out.gp2_wheelSpin_13C_lr = p->wheelSpin_13C[WHEEL_RL];
    out.gp2_wheelSpin_13C_rr = p->wheelSpin_13C[WHEEL_RR];

    out.gp2_notOnDamper_lf = p->notOnDamper[WHEEL_FL];
    out.gp2_notOnDamper_rf = p->notOnDamper[WHEEL_FR];
    out.gp2_notOnDamper_lr = p->notOnDamper[WHEEL_RL];
    out.gp2_notOnDamper_rr = p->notOnDamper[WHEEL_RR];

    out.gp2_calc_248_lf = p->calc_248[WHEEL_FL];
    out.gp2_calc_248_rf = p->calc_248[WHEEL_FR];
    out.gp2_calc_248_lr = p->calc_248[WHEEL_RL];
    out.gp2_calc_248_rr = p->calc_248[WHEEL_RR];

    out.gp2_wheel_2AC_lf = p->wheel_2AC[WHEEL_FL];
    out.gp2_wheel_2AC_rf = p->wheel_2AC[WHEEL_FR];
    out.gp2_wheel_2AC_lr = p->wheel_2AC[WHEEL_RL];
    out.gp2_wheel_2AC_rr = p->wheel_2AC[WHEEL_RR];

    out.valid = true;

    return true;
}