#include "../PluginStructs/P179_data_struct.h"

#ifdef USES_P179

# include "../ESPEasyCore/Controller.h"
# include "../Globals/CPlugins.h"
# include "../Globals/Settings.h"
# include "../Helpers/ESPEasy_Storage.h"
# include "../Helpers/Numerical.h"
# include "../Helpers/StringConverter.h"
# include "../Helpers/StringConverter_Numerical.h"
# include "../WebServer/Markup.h"
# include "../WebServer/HTML_wrappers.h"

namespace {

// Slave status flags (ID 0, low byte)
constexpr uint8_t P179_STATUS_FAULT      = 0x01;
constexpr uint8_t P179_STATUS_CH_ACTIVE  = 0x02;
constexpr uint8_t P179_STATUS_DHW_ACTIVE = 0x04;
constexpr uint8_t P179_STATUS_FLAME      = 0x08;

const __FlashStringHelper* P179_requestName(P179_request_e request) {
  switch (request) {
    case P179_request_e::Status:      return F("Status");
    case P179_request_e::SetCH:       return F("CH setpoint");
    case P179_request_e::Flow:        return F("Flow temperature");
    case P179_request_e::Modulation:  return F("Modulation");
    case P179_request_e::Return:      return F("Return temperature");
    case P179_request_e::DHWTemp:     return F("DHW temperature");
    case P179_request_e::Pressure:    return F("CH pressure");
    case P179_request_e::Outside:     return F("Outside temperature");
    case P179_request_e::MaxCHSet:    return F("Max. CH setpoint");
    case P179_request_e::SetDHW:      return F("DHW setpoint");
    case P179_request_e::Fault:       return F("Fault flags");
    case P179_request_e::NR_REQUESTS: break;
  }
  return F("");
}

} // namespace

P179_data_struct::P179_data_struct(struct EventStruct *event) :
  _pinIn(CONFIG_PIN1),
  _pinOut(CONFIG_PIN2),
  _chEnabled(P179_CH_ENABLED == 1),
  _dhwEnabled(P179_DHW_ENABLED == 1),
  _chSetpoint(limitSetpoint(P179_CH_SETPOINT)),
  _dhwSetpoint(limitSetpoint(P179_DHW_SETPOINT))
{}

P179_data_struct::~P179_data_struct() {
  if (_ot != nullptr) {
    delete _ot; // Destructor detaches the interrupt
    _ot = nullptr;
  }
}

bool P179_data_struct::init() {
  if ((_pinIn < 0) || (_pinOut < 0)) {
    return false;
  }
  _ot = new (std::nothrow) OpenTherm(_pinIn, _pinOut);

  if (_ot == nullptr) {
    return false;
  }

  // Note: the library keeps the bus idle for 1 second here, to wake up the boiler
  _ot->begin();

  if (loglevelActiveFor(LOG_LEVEL_INFO)) {
    addLog(LOG_LEVEL_INFO, strformat(F("OT   : Initialized, in: GPIO-%d, out: GPIO-%d"), _pinIn, _pinOut));
  }
  return true;
}

float P179_data_struct::limitSetpoint(float temperature) {
  if (isnan(temperature) || (temperature < 0.0f)) {
    return 0.0f;
  }

  if (temperature > 100.0f) {
    return 100.0f;
  }
  return temperature;
}

bool P179_data_struct::isOnline() const {
  return _online;
}

void P179_data_struct::loop() {
  if (_ot == nullptr) {
    return;
  }
  _ot->process();

  if (_waiting) {
    const OpenThermResponseStatus status = _ot->getLastResponseStatus();

    if (status != OpenThermResponseStatus::NONE) {
      _waiting = false;
      handleResponse(_ot->getLastResponse(), status);
    }
    return;
  }
  checkOnlineState();

  // The library waits 100 msec after a response before it is ready for the next request
  if (_ot->isReady() && (timePassedSince(_lastRequest) >= P179_REQUEST_INTERVAL_MS)) {
    sendNextRequest();
  }
}

bool P179_data_struct::isRequestActive(P179_request_e request) const {
  switch (request) {
    case P179_request_e::Status:
    case P179_request_e::SetCH:
      return true; // Always needed to control the boiler
    case P179_request_e::SetDHW:
      break; // Written when configured, otherwise read from the boiler
    case P179_request_e::Fault:

      if (!_statusValid || ((_status & P179_STATUS_FAULT) == 0)) {
        return false;
      }
      break;
    default:
      break;
  }

  // Not supported by this boiler?
  return _invalidCount[static_cast<uint8_t>(request)] < P179_MAX_INVALID_REPLIES;
}

void P179_data_struct::sendNextRequest() {
  P179_request_e request = P179_request_e::Status;

  if (_forced != P179_request_e::NR_REQUESTS) {
    // A setting was changed by a command, send it right away
    request = _forced;
    _forced = P179_request_e::NR_REQUESTS;
  } else if (_statusNext) {
    request = P179_request_e::Status;
  } else {
    // Rotate through the other requests, skipping the ones that are not needed
    constexpr uint8_t nrOther = static_cast<uint8_t>(P179_request_e::NR_REQUESTS) - 1;

    for (uint8_t i = 0; i < nrOther; ++i) {
      const P179_request_e candidate = static_cast<P179_request_e>(1 + _rotation);
      _rotation = (_rotation + 1) % nrOther;

      if (isRequestActive(candidate)) {
        request = candidate;
        break;
      }
    }
  }
  _statusNext = !_statusNext;

  if (_ot->sendRequestAsync(buildRequest(request))) {
    _pending = request;
    _waiting = true;
  }
  _lastRequest = millis();
}

unsigned long P179_data_struct::buildRequest(P179_request_e request) const {
  switch (request) {
    case P179_request_e::Status:
      return OpenTherm::buildSetBoilerStatusRequest(_chEnabled, _dhwEnabled);
    case P179_request_e::SetCH:
      return OpenTherm::buildSetBoilerTemperatureRequest(_chSetpoint);
    case P179_request_e::Flow:
      return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::Tboiler, 0);
    case P179_request_e::Modulation:
      return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::RelModLevel, 0);
    case P179_request_e::Return:
      return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::Tret, 0);
    case P179_request_e::DHWTemp:
      return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::Tdhw, 0);
    case P179_request_e::Pressure:
      return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::CHPressure, 0);
    case P179_request_e::Outside:
      return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::Toutside, 0);
    case P179_request_e::MaxCHSet:
      return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::MaxTSet, 0);
    case P179_request_e::SetDHW:

      if (_dhwSetpoint <= 0.0f) {
        return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::TdhwSet, 0);
      }
      return OpenTherm::buildRequest(OpenThermMessageType::WRITE_DATA,
                                     OpenThermMessageID::TdhwSet,
                                     OpenTherm::temperatureToData(_dhwSetpoint));
    case P179_request_e::Fault:
      return OpenTherm::buildRequest(OpenThermMessageType::READ_DATA, OpenThermMessageID::ASFflags, 0);
    case P179_request_e::NR_REQUESTS:
      break;
  }
  return OpenTherm::buildSetBoilerStatusRequest(_chEnabled, _dhwEnabled);
}

void P179_data_struct::handleResponse(unsigned long response, OpenThermResponseStatus status) {
  if (_pending == P179_request_e::NR_REQUESTS) {
    return;
  }
  const P179_request_e request = _pending;
  const uint8_t index          = static_cast<uint8_t>(request);
  _pending = P179_request_e::NR_REQUESTS;

  if (status != OpenThermResponseStatus::SUCCESS) {
    ++_errorCount;

    if (status == OpenThermResponseStatus::INVALID) {
      // A proper reply with DATA-INVALID or UNKNOWN-DATAID means the boiler does not support this data-ID
      const OpenThermMessageType type = OpenTherm::getMessageType(response);

      if (!OpenTherm::parity(response) &&
          ((type == OpenThermMessageType::DATA_INVALID) || (type == OpenThermMessageType::UNKNOWN_DATA_ID)) &&
          (_invalidCount[index] < P179_MAX_INVALID_REPLIES)) {
        ++_invalidCount[index];

        if ((_invalidCount[index] == P179_MAX_INVALID_REPLIES) && loglevelActiveFor(LOG_LEVEL_INFO)) {
          addLog(LOG_LEVEL_INFO, concat(F("OT   : Not supported by boiler: "), P179_requestName(request)));
        }
      }
    }
    # ifndef BUILD_NO_DEBUG

    if (loglevelActiveFor(LOG_LEVEL_DEBUG)) {
      addLog(LOG_LEVEL_DEBUG, strformat(F("OT   : %s: %s, response 0x%08X"),
                                        String(P179_requestName(request)).c_str(),
                                        OpenTherm::statusToString(status),
                                        static_cast<unsigned int>(response)));
    }
    # endif // ifndef BUILD_NO_DEBUG
    return;
  }

  _invalidCount[index] = 0;
  _lastSuccess         = millis();
  ++_successCount;

  switch (request) {
    case P179_request_e::Status:
      _status      = response & 0xFF;
      _statusValid = true;

      if ((_status & P179_STATUS_FAULT) == 0) {
        _asfFlags = 0;
        _oemFault = 0;
      }
      break;
    case P179_request_e::SetCH:
      _tSet = OpenTherm::getFloat(response); // Setpoint as acknowledged by the boiler
      break;
    case P179_request_e::Flow:
      _tFlow = OpenTherm::getFloat(response);
      break;
    case P179_request_e::Modulation:
      _modulation = OpenTherm::getFloat(response);
      break;
    case P179_request_e::Return:
      _tReturn = OpenTherm::getFloat(response);
      break;
    case P179_request_e::DHWTemp:
      _tDHW = OpenTherm::getFloat(response);
      break;
    case P179_request_e::Pressure:
      _pressure = OpenTherm::getFloat(response);
      break;
    case P179_request_e::Outside:
      _tOutside = OpenTherm::getFloat(response);
      break;
    case P179_request_e::MaxCHSet:
      _maxTSet = OpenTherm::getFloat(response);
      break;
    case P179_request_e::SetDHW:
      _tDHWSet = OpenTherm::getFloat(response);
      break;
    case P179_request_e::Fault:
      _asfFlags = (response >> 8) & 0xFF;
      _oemFault = response & 0xFF;
      break;
    case P179_request_e::NR_REQUESTS:
      break;
  }
  checkOnlineState();
}

void P179_data_struct::checkOnlineState() {
  const bool online = (_successCount > 0) && (timePassedSince(_lastSuccess) < P179_OFFLINE_TIMEOUT_MS);

  if (online == _online) {
    return;
  }
  _online = online;

  if (online) {
    addLog(LOG_LEVEL_INFO, F("OT   : Boiler connected"));
  } else {
    addLog(LOG_LEVEL_ERROR, F("OT   : No valid reply from boiler"));
  }
}

void P179_data_struct::logStatus() const {
  if (!_online) {
    if (loglevelActiveFor(LOG_LEVEL_ERROR)) {
      String log = F("OT   : Offline, ");

      if (_successCount == 0) {
        log += F("no valid reply from boiler since start");
      } else {
        log += strformat(F("no valid reply for %u s"), static_cast<unsigned int>(timePassedSince(_lastSuccess) / 1000));
      }
      log += strformat(F(" (errors: %u)"), static_cast<unsigned int>(_errorCount));
      addLog(LOG_LEVEL_ERROR, log);
    }
    return;
  }

  if (!loglevelActiveFor(LOG_LEVEL_INFO)) {
    return;
  }
  String log;
  log.reserve(200);
  log += F("OT   : Online");

  if (_statusValid) {
    log += strformat(F(", flame: %s, flame request: %s, CH: %s (%s), DHW: %s (%s)"),
                     (_status & P179_STATUS_FLAME) ? "on" : "off",
                     _chEnabled ? "yes" : "no",
                     (_status & P179_STATUS_CH_ACTIVE) ? "on" : "off",
                     _chEnabled ? "enabled" : "disabled",
                     (_status & P179_STATUS_DHW_ACTIVE) ? "on" : "off",
                     _dhwEnabled ? "enabled" : "disabled");

    if (_status & P179_STATUS_FAULT) {
      log += strformat(F(", FAULT (ASF: 0x%02X, OEM: %u)"), _asfFlags, static_cast<unsigned int>(_oemFault));
    }
  }

  const struct {
    const __FlashStringHelper *label;
    float                      value;
    const __FlashStringHelper *unit;
  } values[] = {
    { F("Tflow"),      _tFlow,      F("C") },
    { F("Treturn"),    _tReturn,    F("C") },
    { F("Toutside"),   _tOutside,   F("C") },
    { F("Tdhw"),       _tDHW,       F("C") },
    { F("Tset"),       _tSet,       F("C") },
    { F("TdhwSet"),    _tDHWSet,    F("C") },
    { F("Modulation"), _modulation, F("%") },
    { F("Pressure"),   _pressure,   F("bar") },
  };

  for (const auto& v : values) {
    if (!isnan(v.value)) {
      log += F(", ");
      log += v.label;
      log += ':';
      log += ' ';
      log += toString(v.value, 1);
      log += v.unit;
    }
  }
  log += strformat(F(", setpoint: %sC (ok: %u, errors: %u)"),
                   toString(_chSetpoint, 1).c_str(),
                   static_cast<unsigned int>(_successCount),
                   static_cast<unsigned int>(_errorCount));
  addLog(LOG_LEVEL_INFO, log);
}

bool P179_data_struct::plugin_read(struct EventStruct *event) {
  // Called at the task Interval: periodic status log of the connection and the boiler state
  logStatus();

  # if FEATURE_MQTT

  if (P179_PUBLISH_ALL == 1) {
    publishAllValues(event);
  }
  # endif // if FEATURE_MQTT

  if (!_online) {
    return false;
  }

  for (uint8_t i = 0; i < VARS_PER_TASK; ++i) {
    const float value = getValue(getSelectedValue(event, i));

    if (!isnan(value)) {
      UserVar.setFloat(event->TaskIndex, i, value);
    }
  }
  return true;
}

# if FEATURE_MQTT
void P179_data_struct::publishAllValues(struct EventStruct *event) const {
  const controllerIndex_t controllerIndex = firstEnabledMQTT_ControllerIndex();

  if (!validControllerIndex(controllerIndex)) {
    return;
  }

  String pubTemplate;
  bool   retain = false;
  {
    MakeControllerSettings(ControllerSettings);

    if (!AllocatedControllerSettings()) {
      return;
    }
    LoadControllerSettings(controllerIndex, *ControllerSettings);
    pubTemplate = ControllerSettings->Publish;
    retain      = ControllerSettings->mqtt_retainFlag();
  }

  if (pubTemplate.isEmpty()) {
    pubTemplate = F("%sysname%/%tskname%/%valname%");
  }

  // Values selected as task values are already sent by the controller itself, when it is enabled for this task
  const bool taskSendsToController = Settings.TaskDeviceSendData[controllerIndex][event->TaskIndex];

  for (uint8_t v = 0; v < static_cast<uint8_t>(P179_value_e::NR_VALUES); ++v) {
    const P179_value_e value = static_cast<P179_value_e>(v);

    if (taskSendsToController && isSelectedValue(event, value)) {
      continue;
    }
    const float f = getValue(value);

    if (isnan(f)) {
      continue; // Not (yet) received from the boiler
    }
    String topic = pubTemplate;
    topic.replace(F("%valname%"), valueName(value, false));
    parseControllerVariables(topic, event, false);
    MQTTpublish(controllerIndex, event->TaskIndex, std::move(topic), toString(f, valueDecimals(value)), retain);
  }
}

# endif // if FEATURE_MQTT

const __FlashStringHelper * P179_data_struct::valueName(P179_value_e value, bool displayString) {
  switch (value) {
    case P179_value_e::Tflow:      return displayString ? F("Flow temperature") : F("Tflow");
    case P179_value_e::Tset:       return displayString ? F("CH setpoint (boiler)") : F("Tset");
    case P179_value_e::Modulation: return displayString ? F("Modulation") : F("Modulation");
    case P179_value_e::Status:     return displayString ? F("Status flags") : F("Status");
    case P179_value_e::Flame:      return displayString ? F("Flame") : F("Flame");
    case P179_value_e::FlameReq:   return displayString ? F("Flame request (CH requested)") : F("FlameReq");
    case P179_value_e::Toutside:   return displayString ? F("Outside temperature") : F("Toutside");
    case P179_value_e::Treturn:    return displayString ? F("Return temperature") : F("Treturn");
    case P179_value_e::Tdhw:       return displayString ? F("DHW temperature") : F("Tdhw");
    case P179_value_e::Pressure:   return displayString ? F("CH pressure") : F("Pressure");
    case P179_value_e::MaxTSet:    return displayString ? F("Max. CH setpoint") : F("MaxTSet");
    case P179_value_e::CHactive:   return displayString ? F("CH active") : F("CHactive");
    case P179_value_e::DHWactive:  return displayString ? F("DHW active") : F("DHWactive");
    case P179_value_e::Fault:      return displayString ? F("Fault") : F("Fault");
    case P179_value_e::Online:     return displayString ? F("Online") : F("Online");
    case P179_value_e::TdhwSet:    return displayString ? F("DHW setpoint (boiler)") : F("TdhwSet");
    case P179_value_e::NR_VALUES:  break;
  }
  return F("");
}

uint8_t P179_data_struct::valueDecimals(P179_value_e value) {
  switch (value) {
    case P179_value_e::Tflow:
    case P179_value_e::Tset:
    case P179_value_e::Toutside:
    case P179_value_e::Treturn:
    case P179_value_e::Tdhw:
    case P179_value_e::MaxTSet:
    case P179_value_e::TdhwSet:
    case P179_value_e::Pressure:
      return 1;
    default:
      break;
  }
  return 0;
}

P179_value_e P179_data_struct::getSelectedValue(struct EventStruct *event, uint8_t varNr) {
  // Tasks created before the values were selectable have all selections at 0:
  // use the previous fixed values Tflow, Tset, Modulation, Status
  bool allZero = true;

  for (uint8_t i = 0; i < VARS_PER_TASK && allZero; ++i) {
    allZero = PCONFIG(P179_QUERY1_CONFIG_POS + i) == 0;
  }

  if (allZero) {
    return static_cast<P179_value_e>(varNr); // Tflow (0), Tset (1), Modulation (2), Status (3)
  }
  const int choice = PCONFIG(P179_QUERY1_CONFIG_POS + varNr);

  if ((choice < 0) || (choice >= static_cast<int>(P179_value_e::NR_VALUES))) {
    return P179_value_e::Tflow;
  }
  return static_cast<P179_value_e>(choice);
}

bool P179_data_struct::isSelectedValue(struct EventStruct *event, P179_value_e value) {
  for (uint8_t i = 0; i < VARS_PER_TASK; ++i) {
    if (getSelectedValue(event, i) == value) {
      return true;
    }
  }
  return false;
}

float P179_data_struct::getValue(P179_value_e value) const {
  switch (value) {
    case P179_value_e::Tflow:      return _tFlow;
    case P179_value_e::Tset:       return _tSet;
    case P179_value_e::Modulation: return _modulation;
    case P179_value_e::Toutside:   return _tOutside;
    case P179_value_e::Treturn:    return _tReturn;
    case P179_value_e::Tdhw:       return _tDHW;
    case P179_value_e::Pressure:   return _pressure;
    case P179_value_e::MaxTSet:    return _maxTSet;
    case P179_value_e::TdhwSet:    return _tDHWSet;
    case P179_value_e::FlameReq:   return _chEnabled ? 1.0f : 0.0f;
    case P179_value_e::Online:     return _online ? 1.0f : 0.0f;
    default:
      break;
  }

  if (!_statusValid) {
    return NAN;
  }

  switch (value) {
    case P179_value_e::Status:    return _status;
    case P179_value_e::Flame:     return (_status & P179_STATUS_FLAME) ? 1.0f : 0.0f;
    case P179_value_e::CHactive:  return (_status & P179_STATUS_CH_ACTIVE) ? 1.0f : 0.0f;
    case P179_value_e::DHWactive: return (_status & P179_STATUS_DHW_ACTIVE) ? 1.0f : 0.0f;
    case P179_value_e::Fault:     return (_status & P179_STATUS_FAULT) ? 1.0f : 0.0f;
    default:
      break;
  }
  return NAN;
}

String P179_data_struct::getValueString(P179_value_e value) const {
  const float v = getValue(value);

  if (isnan(v)) {
    return F("-");
  }
  return toString(v, valueDecimals(value));
}

bool P179_data_struct::plugin_write(struct EventStruct *event, const String& string) {
  if (!equals(parseString(string, 1), F("opentherm"))) {
    return false;
  }
  const String subcommand = parseString(string, 2);
  float value{};

  if (!validFloatFromString(parseString(string, 3), value)) {
    return false;
  }

  if (equals(subcommand, F("setpoint"))) {
    _chSetpoint      = limitSetpoint(value);
    P179_CH_SETPOINT = _chSetpoint;
    _forced          = P179_request_e::SetCH;
  } else if (equals(subcommand, F("dhwsetpoint"))) {
    _dhwSetpoint      = limitSetpoint(value);
    P179_DHW_SETPOINT = _dhwSetpoint;

    if (_dhwSetpoint > 0.0f) {
      _invalidCount[static_cast<uint8_t>(P179_request_e::SetDHW)] = 0;
      _forced                                                     = P179_request_e::SetDHW;
    }
  } else if (equals(subcommand, F("ch"))) {
    // Runtime only: not stored in the settings, so after a reboot the 'at boot' setting applies again
    _chEnabled = value != 0.0f;
    _forced    = P179_request_e::Status;
  } else if (equals(subcommand, F("dhw"))) {
    // Runtime only, see above
    _dhwEnabled = value != 0.0f;
    _forced     = P179_request_e::Status;
  } else {
    return false;
  }
  return true;
}

bool P179_data_struct::plugin_get_config_value(struct EventStruct *event, String& string) const {
  const String key = parseString(string, 1, '.');

  // Settings
  if (equals(key, F("setpoint"))) { string = toString(_chSetpoint, 1); return true; }

  if (equals(key, F("dhwsetpoint"))) { string = toString(_dhwSetpoint, 1); return true; }

  if (equals(key, F("ch"))) { string = String(_chEnabled ? 1 : 0); return true; }

  if (equals(key, F("dhw"))) { string = String(_dhwEnabled ? 1 : 0); return true; }

  // Communication state
  if (equals(key, F("errors"))) { string = String(_errorCount); return true; }

  // Values from the boiler, by (short) value name, e.g. [<taskname>#toutside]
  for (uint8_t v = 0; v < static_cast<uint8_t>(P179_value_e::NR_VALUES); ++v) {
    const P179_value_e value = static_cast<P179_value_e>(v);

    if (key.equalsIgnoreCase(valueName(value, false))) {
      const float f = getValue(value);

      if (isnan(f)) {
        return false;
      }
      string = toString(f, valueDecimals(value));
      return true;
    }
  }

  if (!_statusValid) {
    return false;
  }

  if (equals(key, F("asf"))) { string = String(_asfFlags); return true; }

  if (equals(key, F("oemfault"))) { string = String(_oemFault); return true; }

  return false;
}

void P179_data_struct::webform_show_status() const {
  addFormSubHeader(F("Boiler status"));

  addRowLabel(F("Connection"));
  addHtml(_online ? F("Online") : F("Offline"));
  addHtml(strformat(F(" (%u ok, %u errors)"),
                    static_cast<unsigned int>(_successCount),
                    static_cast<unsigned int>(_errorCount)));

  // Current CH/DHW state with a button that toggles it right away, using the runtime only
  // opentherm,ch / opentherm,dhw commands: no reboot, no settings (flash) write.
  addHtml(F("<script>function otT(c,v){fetch('/control?cmd=opentherm,'+c+','+v).then(function(){setTimeout(function(){location.reload()},500)})}</script>"));
  const __FlashStringHelper *labels[] = { F("CH now"), F("DHW now") };
  const char *cmds[]                  = { "ch", "dhw" };
  const bool  states[]                = { _chEnabled, _dhwEnabled };

  for (uint8_t i = 0; i < 2; ++i) {
    addRowLabel(labels[i]);
    addHtml(states[i] ? F("<b>Enabled</b> ") : F("<b>Disabled</b> "));
    addHtml(strformat(F("<button type='button' class='button' onclick=\"otT('%s',%d)\">%s</button>"),
                      cmds[i], states[i] ? 0 : 1, states[i] ? "Disable" : "Enable"));
  }
  addFormNote(F("Changes the state right away, without saving. After a reboot the 'enabled at boot' setting applies again."));

  if (!_statusValid) {
    return;
  }
  addRowLabel(F("State"));
  addHtml(strformat(F("Flame: %s, flame request: %s, CH: %s, DHW: %s"),
                    (_status & P179_STATUS_FLAME) ? "on" : "off",
                    _chEnabled ? "yes" : "no",
                    (_status & P179_STATUS_CH_ACTIVE) ? "on" : "off",
                    (_status & P179_STATUS_DHW_ACTIVE) ? "on" : "off"));

  if (_status & P179_STATUS_FAULT) {
    addRowLabel(F("Fault"));
    addHtml(strformat(F("ASF flags: 0x%02X, OEM fault code: %u"), _asfFlags, static_cast<unsigned int>(_oemFault)));
  }

  const struct {
    const __FlashStringHelper *label;
    float                      value;
    const __FlashStringHelper *unit;
  } values[] = {
    { F("Flow temperature"),   _tFlow,      F("&deg;C") },
    { F("Return temperature"), _tReturn,    F("&deg;C") },
    { F("Outside temperature"), _tOutside,  F("&deg;C") },
    { F("DHW temperature"),    _tDHW,       F("&deg;C") },
    { F("Boiler CH setpoint"), _tSet,       F("&deg;C") },
    { F("Max. CH setpoint"),   _maxTSet,    F("&deg;C") },
    { F("Boiler DHW setpoint"), _tDHWSet,   F("&deg;C") },
    { F("Modulation"),         _modulation, F("%") },
    { F("CH pressure"),        _pressure,   F("bar") },
  };

  for (const auto& v : values) {
    if (!isnan(v.value)) {
      addRowLabel(v.label);
      addHtml(toString(v.value, 1));
      addHtml(' ');
      addHtml(v.unit);
    }
  }
}

#endif // ifdef USES_P179
