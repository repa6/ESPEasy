#include "../Helpers/MainLoopWatchdog.h"

#if FEATURE_MAIN_LOOP_WATCHDOG

# include "../Helpers/StringConverter.h"

# include <atomic>
# include <esp_attr.h>
# include <freertos/FreeRTOS.h>
# include <freertos/task.h>

# if CONFIG_IDF_TARGET_ARCH_XTENSA
#  include <esp_cpu_utils.h>
#  include <esp_debug_helpers.h>
#  include <esp_private/esp_ipc.h>
#  include <esp_private/freertos_debug.h>
#  include <xtensa_context.h>
# endif // if CONFIG_IDF_TARGET_ARCH_XTENSA

// See Arduino core main.cpp
extern TaskHandle_t loopTaskHandle;

namespace MainLoopWatchdog {

constexpr uint32_t HANG_INFO_MAGIC      = 0x4C4F4F50;
constexpr uint32_t CHECK_INTERVAL_MSEC  = 10000;
constexpr uint32_t CONFIRM_DELAY_MSEC   = 1000;
constexpr uint32_t BACKTRACE_MAX_DEPTH  = 12;
constexpr uint32_t BACKTRACE_WAIT_MSEC  = 1000;

struct HangInfo {
  uint32_t magic;
  uint32_t duration_sec;
  uint32_t depth;
  uint32_t pc[BACKTRACE_MAX_DEPTH];
};

// Kept during a restart, random content after power on.
static RTC_NOINIT_ATTR HangInfo rtc_hangInfo;

static HangInfo lastHang{};

static std::atomic<uint32_t>lastFeed{ 0 };

# if CONFIG_IDF_TARGET_ARCH_XTENSA

// Must run on the same core as the main loop, in a task with higher priority.
// This way the main loop is not running and its registers are saved on its stack.
static void storeBacktrace(void *)
{
  TaskSnapshot_t snapshot{};

  if (vTaskGetSnapshot(loopTaskHandle, &snapshot) != pdTRUE) { return; }

  esp_backtrace_frame_t frame{};
  const XtExcFrame *exc = reinterpret_cast<const XtExcFrame *>(snapshot.pxTopOfStack);

  if (exc->exit != 0) {
    // Task was interrupted
    frame.pc      = exc->pc;
    frame.sp      = exc->a1;
    frame.next_pc = exc->a0;
  } else {
    // Task gave up the CPU by itself, e.g. waiting for a mutex.
    const XtSolFrame *sol = reinterpret_cast<const XtSolFrame *>(snapshot.pxTopOfStack);
    frame.pc      = sol->pc;
    frame.sp      = sol->a1;
    frame.next_pc = sol->a0;
  }

  uint32_t depth = 0;
  bool     valid = true;

  while (valid && depth < BACKTRACE_MAX_DEPTH) {
    rtc_hangInfo.pc[depth] = esp_cpu_process_stack_pc(frame.pc);
    rtc_hangInfo.depth     = ++depth;
    valid                  = frame.next_pc != 0 && esp_backtrace_get_next_frame(&frame);
  }
}

# endif // if CONFIG_IDF_TARGET_ARCH_XTENSA

static uint32_t getSecondsSinceLastFeed()
{
  // Must read lastFeed before calling millis().
  // Otherwise the main loop, running on the other core, may feed in between and then lastFeed is newer than 'now'.
  const uint32_t fed     = lastFeed.load();
  const int32_t  elapsed = static_cast<int32_t>(millis() - fed);

  return elapsed > 0 ? elapsed / 1000 : 0;
}

static void watchdogTask(void *)
{
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(CHECK_INTERVAL_MSEC));

    if (getSecondsSinceLastFeed() < MAIN_LOOP_WATCHDOG_TIMEOUT_SEC) { continue; }

    // Check again, as a restart must never be based on a single reading.
    vTaskDelay(pdMS_TO_TICKS(CONFIRM_DELAY_MSEC));

    const uint32_t duration_sec = getSecondsSinceLastFeed();

    if (duration_sec >= MAIN_LOOP_WATCHDOG_TIMEOUT_SEC) {
      rtc_hangInfo.duration_sec = duration_sec;
      rtc_hangInfo.depth        = 0;
      rtc_hangInfo.magic        = HANG_INFO_MAGIC;

# if CONFIG_IDF_TARGET_ARCH_XTENSA

      // Do not wait for it to finish, as this may never run when the scheduler on the other core is suspended.
      if (esp_ipc_call_nonblocking(xTaskGetCoreID(loopTaskHandle), storeBacktrace, nullptr) == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(BACKTRACE_WAIT_MSEC));
      }
# endif // if CONFIG_IDF_TARGET_ARCH_XTENSA

      // Do not use esp_restart() as its shutdown handlers may have to wait for something held by the main loop.
      abort();
    }
  }
}

void readLastHang()
{
  if ((rtc_hangInfo.magic == HANG_INFO_MAGIC) && (rtc_hangInfo.depth <= BACKTRACE_MAX_DEPTH)) {
    lastHang = rtc_hangInfo;
  }
  rtc_hangInfo.magic = 0;
}

void begin()
{
  feed();
  xTaskCreatePinnedToCore(watchdogTask, "loopWatchdog", 3072, nullptr, 5, nullptr, 0);
}

void feed() { lastFeed.store(millis()); }

String getLastHang()
{
  if (lastHang.magic != HANG_INFO_MAGIC) { return EMPTY_STRING; }

  String res = strformat(F("Main loop stuck for %u sec"), lastHang.duration_sec);

  for (uint32_t i = 0; i < lastHang.depth; ++i) {
    res += strformat(F(" 0x%08x"), lastHang.pc[i]);
  }
  return res;
}

} // namespace MainLoopWatchdog

#endif // if FEATURE_MAIN_LOOP_WATCHDOG
