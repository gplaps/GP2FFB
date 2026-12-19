#pragma once

#include <dinput.h>
#include "../telemetry_reader.h"


void ApplyPeriodicVibrationEffect(const RawTelemetry& current,
    IDirectInputEffect* periodicVibrationEffect,
    bool enableVibrationForce,
    double masterForceScale,
    double vibrationForceScale);

// Stops the kerb vibration if it is running (paused, menus, game closed, effect turned off)
void StopPeriodicVibrationEffect(IDirectInputEffect* periodicVibrationEffect);

// Forget that the effect was running, for when the wheel was lost and has to start from scratch
void ResetPeriodicVibrationState();

// Is the wheel vibrating right now?
bool IsPeriodicVibrationRunning();

// Function to create the periodic vibration effect
HRESULT CreatePeriodicVibrationEffect(IDirectInputDevice8* device, IDirectInputEffect** periodicVibrationEffect);

// Function to cleanup periodic effects
void CleanupPeriodicEffect(IDirectInputEffect* periodicVibrationEffect);