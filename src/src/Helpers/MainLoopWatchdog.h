#ifndef HELPERS_MAINLOOPWATCHDOG_H
#define HELPERS_MAINLOOPWATCHDOG_H

#include "../../ESPEasy_common.h"

#if FEATURE_MAIN_LOOP_WATCHDOG

/*********************************************************************************************\
* Restart the ESP when the main loop is stuck.
*
* The task watchdog of the ESP32 only checks the idle task on core 0, where the main loop runs on core 1.
* So without this check, a stuck main loop means no rules, plugins, controllers or web server until power cycled.
*
* Where the main loop was stuck is kept in RTC memory and added to the reset reason after the restart.
* Use addr2line with the .elf file of the same build to decode the addresses.
\*********************************************************************************************/

// Must be longer than any valid action blocking the main loop, like uploading new firmware.
# ifndef MAIN_LOOP_WATCHDOG_TIMEOUT_SEC
#  define MAIN_LOOP_WATCHDOG_TIMEOUT_SEC 300
# endif // ifndef MAIN_LOOP_WATCHDOG_TIMEOUT_SEC

namespace MainLoopWatchdog {

// Get the info stored before the restart. Call once during boot.
void   readLastHang();

// Start checking the main loop.
void   begin();

// Call from the main loop
void   feed();

// Description of the hang which caused the last restart, or empty string when there was none.
String getLastHang();

} // namespace MainLoopWatchdog

#endif // if FEATURE_MAIN_LOOP_WATCHDOG

#endif // ifndef HELPERS_MAINLOOPWATCHDOG_H
