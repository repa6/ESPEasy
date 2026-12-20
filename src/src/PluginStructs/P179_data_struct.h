#ifndef PLUGINSTRUCTS_P179_DATA_STRUCT_H
#define PLUGINSTRUCTS_P179_DATA_STRUCT_H

#include "../../_Plugin_Helper.h"

#ifdef USES_P179

# include <OpenTherm.h>

# define P179_CH_ENABLED            PCONFIG(0)
# define P179_DHW_ENABLED           PCONFIG(1)
# define P179_CH_SETPOINT           PCONFIG_FLOAT(0)
# define P179_DHW_SETPOINT          PCONFIG_FLOAT(1)
# define P179_QUERY1_CONFIG_POS     2 // PCONFIG(2) .. PCONFIG(5): selected output value per task value
# define P179_PUBLISH_ALL           PCONFIG(6) // 1 = publish all values to the MQTT controller at each Interval

// The OpenTherm spec. requires the master to communicate at least once per second.
// We send a request every 500 msec, alternating the Status request with one of the other requests.
# define P179_REQUEST_INTERVAL_MS   500
# define P179_OFFLINE_TIMEOUT_MS    10000 // No valid answer within this time: boiler is considered offline
# define P179_MAX_INVALID_REPLIES   3     // Data-ID rejected this many times in a row: stop asking for it

enum class P179_request_e : uint8_t {
  Status = 0,  // ID 0:  Write master status (CH/DHW enable), read slave status
  SetCH,       // ID 1:  Write CH water setpoint
  Flow,        // ID 25: Boiler flow water temperature
  Modulation,  // ID 17: Relative modulation level
  Return,      // ID 28: Return water temperature
  DHWTemp,     // ID 26: DHW temperature
  Pressure,    // ID 18: CH water pressure
  Outside,     // ID 27: Outside temperature
  MaxCHSet,    // ID 57: Max. CH water setpoint
  SetDHW,      // ID 56: Write DHW setpoint (or read it, when no DHW setpoint is configured)
  Fault,       // ID 5:  Application specific fault flags + OEM fault code

  NR_REQUESTS  // Keep last
};

// Values that can be selected as task value (stored in settings, do not change the order)
enum class P179_value_e : uint8_t {
  Tflow = 0,  // Flow water temperature
  Tset,       // CH setpoint acknowledged by the boiler
  Modulation, // Relative modulation level
  Status,     // Slave status flags
  Flame,      // Flame on (status bit 3)
  FlameReq,   // Flame request: ESPEasy requests CH from the boiler (CH enable bit sent)
  Toutside,   // Outside temperature
  Treturn,    // Return water temperature
  Tdhw,       // DHW temperature
  Pressure,   // CH water pressure
  MaxTSet,    // Max. CH setpoint
  CHactive,   // CH active (status bit 1)
  DHWactive,  // DHW active (status bit 2)
  Fault,      // Fault (status bit 0)
  Online,     // Boiler replied in the last 10 seconds
  TdhwSet,    // DHW setpoint as acknowledged/reported by the boiler

  NR_VALUES   // Keep last
};

struct P179_data_struct : public PluginTaskData_base {
public:

  P179_data_struct(struct EventStruct *event);
  P179_data_struct()                                   = delete;
  P179_data_struct(const P179_data_struct&)            = delete;
  P179_data_struct& operator=(const P179_data_struct&) = delete;
  virtual ~P179_data_struct();

  bool init();

  // Called 50x per second, handles the OpenTherm communication
  void loop();

  bool plugin_read(struct EventStruct *event);

  bool plugin_write(struct EventStruct *event,
                    const String      & string);

  bool plugin_get_config_value(struct EventStruct *event,
                               String            & string) const;

  void webform_show_status() const;

  bool isOnline() const;

  static float limitSetpoint(float temperature);

  // Value selection helpers
  static const __FlashStringHelper* valueName(P179_value_e value,
                                              bool         displayString);
  static uint8_t                    valueDecimals(P179_value_e value);
  static P179_value_e               getSelectedValue(struct EventStruct *event,
                                                     uint8_t             varNr);
  static bool                       isSelectedValue(struct EventStruct *event,
                                                    P179_value_e        value);

  // NAN when not (yet) received from the boiler
  float  getValue(P179_value_e value) const;
  String getValueString(P179_value_e value) const;

private:

  // Publish all values (except those already sent as task values) to the first enabled MQTT controller
  # if FEATURE_MQTT
  void publishAllValues(struct EventStruct *event) const;
  # endif // if FEATURE_MQTT

  void          sendNextRequest();
  unsigned long buildRequest(P179_request_e request) const;
  bool          isRequestActive(P179_request_e request) const;
  void          handleResponse(unsigned long           response,
                               OpenThermResponseStatus status);
  void          checkOnlineState();
  void          logStatus() const;

  OpenTherm *_ot = nullptr;
  int8_t     _pinIn;
  int8_t     _pinOut;

  // Control settings
  bool  _chEnabled;
  bool  _dhwEnabled;
  float _chSetpoint;
  float _dhwSetpoint;

  // Values received from the boiler
  float   _tFlow      = NAN;
  float   _tSet       = NAN;
  float   _modulation = NAN;
  float   _tReturn    = NAN;
  float   _tDHW       = NAN;
  float   _pressure   = NAN;
  float   _maxTSet    = NAN;
  float   _tOutside   = NAN;
  float   _tDHWSet    = NAN;
  uint8_t _status     = 0; // Slave status flags (ID 0, low byte)
  uint8_t _asfFlags   = 0; // Application specific fault flags (ID 5, high byte)
  uint8_t _oemFault   = 0; // OEM fault code (ID 5, low byte)
  bool    _statusValid = false;

  // Communication state
  P179_request_e _pending       = P179_request_e::NR_REQUESTS;
  P179_request_e _forced        = P179_request_e::NR_REQUESTS;
  uint8_t        _rotation      = 0;
  bool           _statusNext    = true;
  bool           _waiting       = false;
  bool           _online        = false;
  uint32_t       _lastRequest   = 0;
  uint32_t       _lastSuccess   = 0;
  uint32_t       _successCount  = 0;
  uint32_t       _errorCount    = 0;
  uint8_t        _invalidCount[static_cast<uint8_t>(P179_request_e::NR_REQUESTS)]{};
};

#endif // ifdef USES_P179
#endif // ifndef PLUGINSTRUCTS_P179_DATA_STRUCT_H
