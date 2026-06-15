// Copyright (c) 2023 Tobias Himmler
//
// This software is released under the MIT License.
// https://opensource.org/licenses/MIT

#include <cassert>
#include <array>    // std::size
#include <string>
#include <string.h> // memcpy
#include "ESP32TWAI.h"

namespace can
{

ESP32TWAI::ESP32TWAI() :
  _lastErrorFunction(DriverStatus::NONE)
{
}

ESP32TWAI::~ESP32TWAI()
{
  stop();
}

esp_err_t ESP32TWAI::begin(gpio_num_t rxPin,
                           gpio_num_t txPin,
                           Baudrate baud,
                           bool enableAlerts,
                           std::size_t rxQueueLength,
                           std::size_t txQueueLength)
{
  twai_general_config_t configGeneral = TWAI_GENERAL_CONFIG_DEFAULT(txPin, rxPin, TWAI_MODE_NORMAL);
  configGeneral.tx_queue_len = static_cast<uint32_t>(txQueueLength);
  configGeneral.rx_queue_len = static_cast<uint32_t>(rxQueueLength);

  configGeneral.alerts_enabled = (true == enableAlerts) ? TWAI_ALERT_ALL : TWAI_ALERT_NONE;

  const twai_filter_config_t configFilter = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  twai_timing_config_t configTiming {};

  switch(baud)
  {
    case Baudrate::BAUD_100KBPS:
      configTiming = TWAI_TIMING_CONFIG_100KBITS();
      break;
    case Baudrate::BAUD_125KBPS:
     configTiming = TWAI_TIMING_CONFIG_125KBITS();
      break;
    case Baudrate::BAUD_250KBPS:
      configTiming = TWAI_TIMING_CONFIG_250KBITS();
      break;
    case Baudrate::BAUD_500KBPS:
      configTiming = TWAI_TIMING_CONFIG_500KBITS();
      break;
    case Baudrate::BAUD_800KBPS:
      configTiming = TWAI_TIMING_CONFIG_800KBITS();
      break;
    case Baudrate::BAUD_1MBPS:
      configTiming = TWAI_TIMING_CONFIG_1MBITS();
      break;
  }

  _lastErrorFunction = DriverStatus::DRIVER_INSTALL;
  if(_installed)
    return ESP_ERR_INVALID_STATE;

  const esp_err_t err = twai_driver_install(&configGeneral, &configTiming, &configFilter);
  if(err != ESP_OK)
    return err;

  _installed = true;
  _lastErrorFunction = DriverStatus::START;
  return twai_start();
}

esp_err_t ESP32TWAI::stop()
{
  if(!_installed)
  {
    _lastErrorFunction = DriverStatus::STOP;
    return ESP_ERR_INVALID_STATE;
  }

  const twai_state_t state = getState();

  // twai_stop() ist nur im Zustand RUNNING erlaubt. In STOPPED oder BUS_OFF
  // kann der Treiber direkt deinstalliert werden.
  if(state == TWAI_STATE_RUNNING)
  {
    _lastErrorFunction = DriverStatus::STOP;
    const esp_err_t err = twai_stop();
    if(err != ESP_OK)
      return err;
  }
  else if(state == TWAI_STATE_RECOVERING)
  {
    // Waehrend der Recovery verweigert der IDF-Treiber das Deinstallieren.
    // Der Aufrufer muss es spaeter erneut versuchen.
    _lastErrorFunction = DriverStatus::STOP;
    return ESP_ERR_INVALID_STATE;
  }

  _lastErrorFunction = DriverStatus::UNINSTALL;
  const esp_err_t err = twai_driver_uninstall();
  if(err == ESP_OK)
    _installed = false;

  return err;
}

esp_err_t ESP32TWAI::start()
{
  _lastErrorFunction = DriverStatus::START;
  return twai_start();
}

esp_err_t ESP32TWAI::initiateRecovery()
{
  _lastErrorFunction = DriverStatus::RECOVERY;
  return twai_initiate_recovery();
}

esp_err_t ESP32TWAI::write(FrameType extd, uint32_t identifier, uint8_t length, uint8_t *buffer)
{
  twai_message_t tx_frame {};
  tx_frame.rtr = 0;
  tx_frame.flags = 0;
  tx_frame.extd = (extd == FrameType::EXTD_FRAME) ? 1 : 0; // 0=11bit, 1=29bit
  tx_frame.data_length_code = length;
  tx_frame.identifier = identifier;

  _lastErrorFunction = DriverStatus::TRANSMIT;

  // check the buffer size
  if (std::size(tx_frame.data) < length)
    return ESP_ERR_NO_MEM;

  memcpy(tx_frame.data, buffer, length);

  return twai_transmit(&tx_frame, pdMS_TO_TICKS(100));
}

esp_err_t ESP32TWAI::read(twai_message_t* ptr_message)
{
  assert(ptr_message);

  twai_status_info_t statusInfo;

  _lastErrorFunction = DriverStatus::STATUS;
  const esp_err_t err = twai_get_status_info(&statusInfo);
  if(err == ESP_OK)
  {
    if(statusInfo.msgs_to_rx > 0)
    {
      _lastErrorFunction = DriverStatus::RECEIVE;
      return twai_receive(ptr_message, pdMS_TO_TICKS(10));
    }
    else
    {
      return ESP_OK;
    }
  }
  else
    return err;
}

uint32_t ESP32TWAI::getAlert() const
{
  uint32_t u32_lAlerts {};
  switch(twai_read_alerts(&u32_lAlerts, pdMS_TO_TICKS(20)))
  {
    case ESP_OK:
      return u32_lAlerts;
    case ESP_ERR_TIMEOUT:
      return 0x10000;
      break;
    case ESP_ERR_INVALID_ARG:
      return 0x20000;
      break;
    case ESP_ERR_INVALID_STATE:
      return 0x30000;
      break;
    default:
      return u32_lAlerts;
    break;
  }
}

twai_status_info_t ESP32TWAI::getStatus() const
{
  twai_status_info_t statusInfo {};
  (void) twai_get_status_info(&statusInfo); // return value not used
  return statusInfo;
}

twai_state_t ESP32TWAI::getState() const
{
  return getStatus().state;
}

bool ESP32TWAI::isRunning() const
{
  return getState() == TWAI_STATE_RUNNING;
}

std::string ESP32TWAI::getErrorText(esp_err_t errNo) const
{
  auto Stringify = [](DriverStatus status)
  {
    switch(status)
    {
      case DriverStatus::DRIVER_INSTALL:
        return std::string("TWAI INSTALL: ");
      case DriverStatus::START:
        return std::string("TWAI START: ");
      case DriverStatus::STOP:
        return std::string("TWAI STOP: ");
      case DriverStatus::UNINSTALL:
        return std::string("TWAI UNINSTALL: ");
      case DriverStatus::TRANSMIT:
        return std::string("TWAI TX: ");
      case DriverStatus::RECEIVE:
        return std::string("TWAI RX: ");
      case DriverStatus::SPEED:
        return std::string("TWAI SPEED: ");
      case DriverStatus::STATUS:
        return std::string("TWAI STATUS: ");
      case DriverStatus::RECOVERY:
        return std::string("TWAI RECOVERY: ");
      case DriverStatus::NONE:
      default:
        return std::string("UNKNOWN"); // No driver call executed yet.
    }
  };

  return Stringify(_lastErrorFunction).append(esp_err_to_name(errNo));
}

} // namespace can
