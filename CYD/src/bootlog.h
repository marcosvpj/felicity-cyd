#pragma once
#include <stddef.h>
#include <stdint.h>
#include "bootlog_ring.h"

// Persistent record of recent boots, so a restart loop can be diagnosed after
// the fact: it survives power cycles and is printed over serial on every boot.

// Call once, early in setup(): opens this boot's record and prints history.
// Also starts logging WiFi disconnect reasons, so call before WiFi.begin().
void bootLogBegin();

// Records how far this boot got, along with the current WiFi state.
void bootLogStage(BootStage stage);

// Short summaries for the on-screen status messages.
void bootLogBootLine(char* buf, size_t sz);  // boot number and reset reason
void bootLogWifiLine(char* buf, size_t sz);  // WiFi status and disconnect reason
