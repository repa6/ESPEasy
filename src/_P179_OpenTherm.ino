#include "_Plugin_Helper.h"
#ifdef USES_P179

// #######################################################################################################
// ################################ Plugin 179: Energy (Heat) - OpenTherm boiler ########################
// #######################################################################################################

/** Changelog:
 * 2026-12-25 repa6: Device page shows the current CH and DHW state, with a button to toggle each right away
 *                   (runtime only, no reboot and no settings write)
 * 2026-12-20 repa6: Extra values keep their decimals, and the Devices page auto-refresh no longer mixes up the
 *                   extra values (/json writes Flame, FlameReq, Toutside first, like the Devices page)
 * 2026-12-20 repa6: /json lists all boiler values (not only the 4 task values), the Devices page still shows 3 extra
 * 2026-12-20 repa6: Fix: no values at all on the Devices page and in /json when Flame, FlameReq and Toutside
 *                   were all selected as task values
 * 2026-12-20 repa6: opentherm,ch and opentherm,dhw only change the runtime state, they are never stored,
 *                   so after a reboot CH/DHW start with the 'enabled at boot' settings (default: on)
 * 2026-12-20 repa6: Add DHW setpoint value (TdhwSet), read from the boiler when no DHW setpoint is configured
 * 2026-12-20 repa6: Option to publish all values (not only the 4 task values) to the MQTT controller at each Interval
 * 2026-12-07 repa6: Read outside temperature (ID 27), add Flame request. The 4 task values are now selectable,
 *                   Flame, Flame request and Toutside are always shown on the Devices page
 * 2026-12-07 repa6: Periodic status log (at the task Interval) with the connection state and the boiler state
 * 2026-12-06 repa6: Port of the 2019 OpenTherm boiler plugin by okar1 (okar1/ESPEasy-OpenTherm, then P082)
 *                   to the current plugin structure. Uses the OpenTherm library by Ihor Melnyk (v1.1.5).
 *                   - Non-blocking communication (async requests, polled 50x per second)
 *                   - CH/DHW enable, CH setpoint and DHW setpoint via settings and commands
 *                   - Reads flow, return and DHW temperature, modulation, pressure, max. CH setpoint, fault flags
 *
 * Hardware: an OpenTherm adapter, for example http://ihormelnyk.com/opentherm_adapter
 * Tested originally with a Bosch Gas 6000 boiler.
 */

/** Commands:
 * opentherm,setpoint,<temperature>     : Set the CH water setpoint (°C)
 * opentherm,dhwsetpoint,<temperature>  : Set the DHW setpoint (°C), 0 = do not send a DHW setpoint
 * opentherm,ch,<0|1>                   : Disable/enable central heating (runtime only, never stored)
 * opentherm,dhw,<0|1>                  : Disable/enable domestic hot water (runtime only, never stored)
 * Changes are applied immediately. Setpoint changes can be kept after a reboot with the 'save' command,
 * CH/DHW always start with the 'enabled at boot' settings.
 */

# define PLUGIN_179
# define PLUGIN_ID_179         179
# define PLUGIN_NAME_179       "Energy (Heat) - OpenTherm boiler"

# include "./src/PluginStructs/P179_data_struct.h"

boolean Plugin_179(uint8_t function, struct EventStruct *event, String& string)
{
  boolean success = false;

  switch (function)
  {
    case PLUGIN_DEVICE_ADD:
    {
      auto& dev = Device[++deviceCount];
      dev.Number         = PLUGIN_ID_179;
      dev.Type           = DEVICE_TYPE_DUAL;
      dev.VType          = Sensor_VType::SENSOR_TYPE_QUAD;
      dev.FormulaOption  = true;
      dev.ValueCount     = 4;
      dev.OutputDataType = Output_Data_type_t::Simple;
      dev.SendDataOption = true;
      dev.TimerOption    = true;
      dev.PluginStats    = true;
      dev.setPin2Direction(gpio_direction::gpio_output);
      break;
    }

    case PLUGIN_GET_DEVICENAME:
    {
      string = F(PLUGIN_NAME_179);
      break;
    }

    case PLUGIN_GET_DEVICEVALUENAMES:
    {
      for (uint8_t i = 0; i < VARS_PER_TASK; ++i) {
        const P179_value_e choice = P179_data_struct::getSelectedValue(event, i);
        ExtraTaskSettings.setTaskDeviceValueName(i, P179_data_struct::valueName(choice, false));
        ExtraTaskSettings.TaskDeviceValueDecimals[i] = P179_data_struct::valueDecimals(choice);
      }
      break;
    }

    case PLUGIN_WEBFORM_LOAD_OUTPUT_SELECTOR:
    {
      constexpr int nrOptions = static_cast<int>(P179_value_e::NR_VALUES);
      const __FlashStringHelper *options[nrOptions];

      for (int i = 0; i < nrOptions; ++i) {
        options[i] = P179_data_struct::valueName(static_cast<P179_value_e>(i), true);
      }

      // Show the actual (possibly migrated) selection, so it is stored on Submit
      int selected[VARS_PER_TASK];

      for (uint8_t i = 0; i < VARS_PER_TASK; ++i) {
        selected[i] = static_cast<int>(P179_data_struct::getSelectedValue(event, i));
      }

      for (uint8_t i = 0; i < VARS_PER_TASK; ++i) {
        PCONFIG(P179_QUERY1_CONFIG_POS + i) = selected[i];
      }

      for (uint8_t i = 0; i < VARS_PER_TASK; ++i) {
        sensorTypeHelper_loadOutputSelector(event, P179_QUERY1_CONFIG_POS + i, i, nrOptions, options);
      }
      break;
    }

    case PLUGIN_WEBFORM_SHOW_VALUES:
    {
      P179_data_struct *P179_data = static_cast<P179_data_struct *>(getPluginTaskData(event->TaskIndex));

      if (nullptr != P179_data) {
        // Always show these on the Devices page, also when not selected as task value
        const P179_value_e extra[] = { P179_value_e::Flame, P179_value_e::FlameReq, P179_value_e::Toutside };
        uint8_t varNr              = VARS_PER_TASK;
        TaskValuesWriterHelper data(event);
        data.setWriteRegularTaskValuesFirst();

        // Same order as on the Devices page first (Flame, FlameReq, Toutside), as its auto-refresh from /json
        // matches the values by number. In /json (event->kvWriter set) add all other boiler values after these.
        for (const P179_value_e v : extra) {
          if (!P179_data_struct::isSelectedValue(event, v)) {
            data.nrDecimals = P179_data_struct::valueDecimals(v);
            data.writeCustom(varNr++, P179_data_struct::valueName(v, false), P179_data->getValueString(v));
          }
        }

        if (event->kvWriter != nullptr) {
          for (uint8_t i = 0; i < static_cast<uint8_t>(P179_value_e::NR_VALUES); ++i) {
            const P179_value_e v = static_cast<P179_value_e>(i);

            if ((v != P179_value_e::Flame) && (v != P179_value_e::FlameReq) && (v != P179_value_e::Toutside) &&
                !P179_data_struct::isSelectedValue(event, v)) {
              data.nrDecimals = P179_data_struct::valueDecimals(v);
              data.writeCustom(varNr++, P179_data_struct::valueName(v, false), P179_data->getValueString(v));
            }
          }
        }

        // The regular task values are written together with the first extra value. When there was no
        // extra value to add, return false so they are written the normal way (else nothing shows at all).
        success = varNr > VARS_PER_TASK;
      }
      break;
    }

    case PLUGIN_GET_DEVICEGPIONAMES:
    {
      event->String1 = formatGpioName_input(F("OT in"));
      event->String2 = formatGpioName_output(F("OT out"));
      break;
    }

    case PLUGIN_SET_DEFAULTS:
    {
      P179_CH_ENABLED   = 1;
      P179_DHW_ENABLED  = 1;
      P179_CH_SETPOINT  = 45.0f;
      P179_DHW_SETPOINT = 0.0f; // Do not send a DHW setpoint

      // Default task values
      PCONFIG(P179_QUERY1_CONFIG_POS)     = static_cast<int>(P179_value_e::Tflow);
      PCONFIG(P179_QUERY1_CONFIG_POS + 1) = static_cast<int>(P179_value_e::Tset);
      PCONFIG(P179_QUERY1_CONFIG_POS + 2) = static_cast<int>(P179_value_e::Modulation);
      PCONFIG(P179_QUERY1_CONFIG_POS + 3) = static_cast<int>(P179_value_e::Status);
      Settings.TaskDeviceTimer[event->TaskIndex] = 30;
      success = true;
      break;
    }

    case PLUGIN_WEBFORM_LOAD:
    {
      addFormSubHeader(F("Boiler control"));
      addFormCheckBox(F("Central heating (CH) enabled at boot"), F("ch"),     P179_CH_ENABLED == 1);
      addFormFloatNumberBox(F("CH water setpoint"),            F("chset"),  P179_CH_SETPOINT,  0.0f, 100.0f, 1, 0.5f);
      addUnit(F("&deg;C"));
      addFormNote(F("The boiler limits this to its own max. CH setpoint. Boilers often ignore setpoints below ~40&deg;C."));

      addFormCheckBox(F("Domestic hot water (DHW) enabled at boot"), F("dhw"),    P179_DHW_ENABLED == 1);
      addFormFloatNumberBox(F("DHW setpoint"),                 F("dhwset"), P179_DHW_SETPOINT, 0.0f, 100.0f, 1, 0.5f);
      addUnit(F("&deg;C"));
      addFormNote(F("0 = do not send a DHW setpoint, keep the setting of the boiler."));

      addFormNote(F("The OpenTherm link is polled continuously, the Interval only determines how often values are sent."));

      addFormSubHeader(F("MQTT"));
      addFormCheckBox(F("Publish all values"), F("puball"), P179_PUBLISH_ALL == 1);
      addFormNote(F("At each Interval, publish all boiler values to the first enabled MQTT controller, using its Publish topic (%valname% = value name)."));

      P179_data_struct *P179_data = static_cast<P179_data_struct *>(getPluginTaskData(event->TaskIndex));

      if (nullptr != P179_data) {
        P179_data->webform_show_status();
      }

      success = true;
      break;
    }

    case PLUGIN_WEBFORM_SAVE:
    {
      P179_CH_ENABLED   = isFormItemChecked(F("ch")) ? 1 : 0;
      P179_DHW_ENABLED  = isFormItemChecked(F("dhw")) ? 1 : 0;
      P179_CH_SETPOINT  = P179_data_struct::limitSetpoint(getFormItemFloat(F("chset")));
      P179_DHW_SETPOINT = P179_data_struct::limitSetpoint(getFormItemFloat(F("dhwset")));
      P179_PUBLISH_ALL  = isFormItemChecked(F("puball")) ? 1 : 0;

      for (uint8_t i = 0; i < VARS_PER_TASK; ++i) {
        const int pconfigIndex = P179_QUERY1_CONFIG_POS + i;
        sensorTypeHelper_saveOutputSelector(event, pconfigIndex, i,
                                            P179_data_struct::valueName(static_cast<P179_value_e>(PCONFIG(pconfigIndex)), false));
      }
      success           = true;
      break;
    }

    case PLUGIN_INIT:
    {
      if (!validGpio(CONFIG_PIN1) || !validGpio(CONFIG_PIN2)) {
        addLog(LOG_LEVEL_ERROR, F("OT   : Both GPIO pins must be configured"));
        break;
      }
      P179_data_struct *P179_data = new (std::nothrow) P179_data_struct(event);
      success = initPluginTaskData(event->TaskIndex, P179_data) && P179_data->init();
      break;
    }

    case PLUGIN_FIFTY_PER_SECOND:
    {
      P179_data_struct *P179_data = static_cast<P179_data_struct *>(getPluginTaskData(event->TaskIndex));

      if (nullptr != P179_data) {
        P179_data->loop();
        success = true;
      }
      break;
    }

    case PLUGIN_READ:
    {
      P179_data_struct *P179_data = static_cast<P179_data_struct *>(getPluginTaskData(event->TaskIndex));

      if (nullptr != P179_data) {
        success = P179_data->plugin_read(event);
      }
      break;
    }

    case PLUGIN_WRITE:
    {
      P179_data_struct *P179_data = static_cast<P179_data_struct *>(getPluginTaskData(event->TaskIndex));

      if (nullptr != P179_data) {
        success = P179_data->plugin_write(event, string);
      }
      break;
    }

    case PLUGIN_GET_CONFIG_VALUE:
    {
      P179_data_struct *P179_data = static_cast<P179_data_struct *>(getPluginTaskData(event->TaskIndex));

      success = (nullptr != P179_data) && P179_data->plugin_get_config_value(event, string);
      break;
    }
  }
  return success;
}

#endif // ifdef USES_P179
