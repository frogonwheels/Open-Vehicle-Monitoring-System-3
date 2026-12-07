/*
;    Project:       Open Vehicle Monitor System
;    Date:          14th March 2017
;
;    Changes:
;    1.0  Initial release
;
;    (C) 2011       Michael Stegen / Stegen Electronics
;    (C) 2011-2017  Mark Webb-Johnson
;    (C) 2011        Sonny Chen @ EPRO/DX
;
; Permission is hereby granted, free of charge, to any person obtaining a copy
; of this software and associated documentation files (the "Software"), to deal
; in the Software without restriction, including without limitation the rights
; to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
; copies of the Software, and to permit persons to whom the Software is
; furnished to do so, subject to the following conditions:
;
; The above copyright notice and this permission notice shall be included in
; all copies or substantial portions of the Software.
;
; THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
; IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
; FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
; AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
; LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
; OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
; THE SOFTWARE.
*/

#include "esp32adc.h"

esp32adc::esp32adc(const char* name, esp32adc_channel_t channel, adc_atten_t attn)
  : pcp(name)
  {
  m_channel = channel;
  m_attn = attn;

#if ESP_IDF_VERSION_MAJOR >= 5
  // ESP-IDF v5: use the adc_oneshot driver (the legacy adc1_config_* /
  // adc1_get_raw API is deprecated). The ESP32 SAR ADC is 12 bit, the
  // legacy width setting has no direct oneshot equivalent.
  adc_oneshot_unit_init_cfg_t init_cfg = {};
  init_cfg.unit_id = ADC_UNIT_1;
  init_cfg.ulp_mode = ADC_ULP_MODE_DISABLE;
  esp_err_t err = adc_oneshot_new_unit(&init_cfg, &m_adc_handle);
  if (err != ESP_OK)
    {
    m_adc_handle = NULL;
    return;
    }

  adc_oneshot_chan_cfg_t chan_cfg = {};
  chan_cfg.atten = m_attn;
  chan_cfg.bitwidth = ADC_BITWIDTH_12;
  err = adc_oneshot_config_channel(m_adc_handle, (adc_channel_t) m_channel, &chan_cfg);
  if (err != ESP_OK)
    {
    adc_oneshot_del_unit(m_adc_handle);
    m_adc_handle = NULL;
    }
#else /* ESP_IDF_VERSION_MAJOR */
  // ESP32 SAR ADC is fixed at 12 bit.
  adc1_config_width(ADC_WIDTH_BIT_12);
  adc1_config_channel_atten(channel,attn);
#endif /* ESP_IDF_VERSION_MAJOR */
  }

esp32adc::~esp32adc()
  {
#if ESP_IDF_VERSION_MAJOR >= 5
  if (m_adc_handle)
    adc_oneshot_del_unit(m_adc_handle);
#endif /* ESP_IDF_VERSION_MAJOR */
  }

int esp32adc::read()
  {
#if defined(CONFIG_OVMS_QEMU_OPENETH) && ESP_IDF_VERSION_MAJOR >= 5
  // The QEMU ESP32 model does not emulate the SAR ADC conversion-done flag,
  // so adc_oneshot_read() spins forever waiting for it. Housekeeping calls
  // this from a high-priority timer task on every 1s tick, which would wedge
  // the whole guest. Return the raw value equivalent to a nominal 12.8V
  // (housekeeping scales by system.adc/factor12v, default 195.7); real
  // hardware is untouched because this is only compiled for the QEMU build.
  return (int)(12.8f * 195.7f);
#elif ESP_IDF_VERSION_MAJOR >= 5
  if (!m_adc_handle)
    return -1;
  int raw = 0;
  esp_err_t err = adc_oneshot_read(m_adc_handle, (adc_channel_t) m_channel, &raw);
  return (err == ESP_OK) ? raw : -1;
#else /* ESP_IDF_VERSION_MAJOR */
  return adc1_get_raw(m_channel);
#endif /* ESP_IDF_VERSION_MAJOR */
  }
