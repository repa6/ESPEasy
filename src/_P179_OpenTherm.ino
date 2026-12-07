#include "_Plugin_Helper.h"
#ifdef USES_P179

// #######################################################################################################
// ################################ Plugin 179: Energy (Heat) - OpenTherm boiler ########################
// #######################################################################################################

/** Changelog:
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
 * opentherm,ch,<0|1>                   : Disable/enable central heating
 * opentherm,dhw,<0|1>                  : Disable/enable domestic hot water
 * Changes are applied immediately, use the 'save' command to keep them after a reboot.
 */

# define PLUGIN_179
# define PLUGIN_ID_179         179
# define PLUGIN_NAME_179       "Energy (Heat) - OpenTherm boiler"
# define PLUGIN_VALUENAME1_179 "Tflow"
# define PLUGIN_VALUENAME2_179 "Tset"
# define PLUGIN_VALUENAME3_179 "Modulation"
# define PLUGIN_VALUENAME4_179 "Status"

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
      strcpy_P(ExtraTaskSettings.TaskDeviceValueNames[0], PSTR(PLUGIN_VALUENAME1_179));
      strcpy_P(ExtraTaskSettings.TaskDeviceValueNames[1], PSTR(PLUGIN_VALUENAME2_179));
      strcpy_P(ExtraTaskSettings.TaskDeviceValueNames[2], PSTR(PLUGIN_VALUENAME3_179));
      strcpy_P(ExtraTaskSettings.TaskDeviceValueNames[3], PSTR(PLUGIN_VALUENAME4_179));

      // Temperatures with 1 decimal, modulation in whole %, 'Status' is a bitmap
      ExtraTaskSettings.TaskDeviceValueDecimals[0] = 1;
      ExtraTaskSettings.TaskDeviceValueDecimals[1] = 1;
      ExtraTaskSettings.TaskDeviceValueDecimals[2] = 0;
      ExtraTaskSettings.TaskDeviceValueDecimals[3] = 0;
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
      Settings.TaskDeviceTimer[event->TaskIndex] = 30;
      success = true;
      break;
    }

    case PLUGIN_WEBFORM_LOAD:
    {
      addFormSubHeader(F("Boiler control"));
      addFormCheckBox(F("Enable central heating (CH)"),        F("ch"),     P179_CH_ENABLED == 1);
      addFormFloatNumberBox(F("CH water setpoint"),            F("chset"),  P179_CH_SETPOINT,  0.0f, 100.0f, 1, 0.5f);
      addUnit(F("&deg;C"));
      addFormNote(F("The boiler limits this to its own max. CH setpoint. Boilers often ignore setpoints below ~40&deg;C."));

      addFormCheckBox(F("Enable domestic hot water (DHW)"),    F("dhw"),    P179_DHW_ENABLED == 1);
      addFormFloatNumberBox(F("DHW setpoint"),                 F("dhwset"), P179_DHW_SETPOINT, 0.0f, 100.0f, 1, 0.5f);
      addUnit(F("&deg;C"));
      addFormNote(F("0 = do not send a DHW setpoint, keep the setting of the boiler."));

      addFormNote(F("The OpenTherm link is polled continuously, the Interval only determines how often values are sent."));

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
