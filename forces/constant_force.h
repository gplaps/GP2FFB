#pragma once
//#include "calculations/slip_angle.h"
//#include "calculations/lateral_load.h"
#include "calculations/vehicle_dynamics.h"
#include "telemetry_reader.h"
#include "settings.h"
#include <dinput.h>
#include <string>

// Include logging
void LogMessage(const std::wstring& msg);

extern IDirectInputEffect* constantForceEffect;

void ApplyConstantForceEffect(const RawTelemetry& current,
    const CalculatedVehicleDynamics& vehicleDynamics,
    double gp2_speedKmh,
    IDirectInputEffect* constantForceEffect,
    bool enableVibrationForce,
    bool enableWeightForce,
    bool enableRateLimit,
    double masterForceScale,
    double deadzoneForceScale,
    double constantForceScale,
    double vibrationForceScale,
    double brakingForceScale,
    double weightForceScale,
    ForceMode forceMode
);