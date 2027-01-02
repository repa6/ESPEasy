#ifndef DATASTRUCTS_LOGSTRUCT_H
#define DATASTRUCTS_LOGSTRUCT_H


#include "../../ESPEasy_common.h"

#include "../DataStructs/LogEntry.h"

#include "../DataTypes/LogLevels.h"

#include <list>

#ifdef ESP32
# include <freertos/FreeRTOS.h>
# include <freertos/semphr.h>
#endif // ifdef ESP32

/*********************************************************************************************\
* LogBuffer
\*********************************************************************************************/
#ifdef ESP32
  # define LOG_STRUCT_MESSAGE_LINES 120
#else
  # ifdef USE_SECOND_HEAP
    #  define LOG_STRUCT_MESSAGE_LINES 60
  # else
    #  if defined(PLUGIN_BUILD_COLLECTION) || defined(PLUGIN_BUILD_DEV)
      #   define LOG_STRUCT_MESSAGE_LINES 10
    #  else
      #   define LOG_STRUCT_MESSAGE_LINES 15
    #  endif // if defined(PLUGIN_BUILD_COLLECTION) || defined(PLUGIN_BUILD_DEV)
  # endif // ifdef USE_SECOND_HEAP
#endif // ifdef ESP32

#ifdef ESP32
  # define LOG_BUFFER_ACTIVE_READ_TIMEOUT 30000
#else
  # define LOG_BUFFER_ACTIVE_READ_TIMEOUT LOG_BUFFER_EXPIRE
#endif // ifdef ESP32

typedef std::list<LogEntry_t> LogEntry_queue;


// Logs can be added from other tasks than the one running the main loop, like the MQTT background connect task.
// So every access to the list of log entries must be done while holding the lock.
struct LogBuffer {

  // Holds the lock for as long as this object is in scope.
  // May be nested within the same task.
  class ScopedLock {
public:

    explicit ScopedLock(const LogBuffer& logBuffer) : _logBuffer(logBuffer) { _logBuffer.lock(); }

    ~ScopedLock() { _logBuffer.unlock(); }

    ScopedLock(const ScopedLock&)            = delete;
    ScopedLock& operator=(const ScopedLock&) = delete;

private:

    const LogBuffer& _logBuffer;
  };

  LogBuffer();

  LogBuffer(const LogBuffer&)            = delete;
  LogBuffer& operator=(const LogBuffer&) = delete;

  void add(LogEntry_t&& logEntry);

  bool isEmpty() const {
    ScopedLock lock(*this);

    return LogEntries.empty();
  }

  // Returns whether a line was retrieved.
  bool getNext(LogDestination logDestination,
               uint32_t     & timestamp,
               String       & message,
               uint8_t      & loglevel);

  // Return true if messages available for given log destination.
  bool hasMessages(LogDestination logDestination);

  bool logActiveRead(LogDestination logDestination) const;

  void clearExpiredEntries();

private:

  void lock() const;
  void unlock() const;

#ifdef ESP32
  StaticSemaphore_t _mutexBuffer{};
  SemaphoreHandle_t _mutex{};
#endif // ifdef ESP32

  LogEntry_queue           LogEntries{};
  uint32_t                 lastReadTimeStamp[NR_LOG_TO_DESTINATIONS]{};
  LogEntry_queue::iterator cache_iterator_pos[NR_LOG_TO_DESTINATIONS]{};

};


#endif // DATASTRUCTS_LOGSTRUCT_H
