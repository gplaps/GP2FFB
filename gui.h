#pragma once

// Settings / status window UI that allows real-time editing and ini management

// === Windows & DirectInput ===
#include <windows.h>

// === Standard Includes ===
#include <cstdint>
#include <string>
#include <vector>

int RunGui(HINSTANCE hInstance, int nCmdShow);

uint64_t GetLogLinesSince(uint64_t since, std::vector<std::wstring>& out);
