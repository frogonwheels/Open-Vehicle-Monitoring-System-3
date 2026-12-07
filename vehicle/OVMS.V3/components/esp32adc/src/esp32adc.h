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

#ifndef __ESP32ADC_H__
#define __ESP32ADC_H__

#include "esp_err.h"
#include "pcp.h"
#include "esp_idf_version.h"

#if ESP_IDF_VERSION_MAJOR >= 5
// ESP-IDF v5: the legacy adc1_channel_t / adc_bits_width_t types belong to
// the deprecated driver/adc.h, whose inclusion emits a build warning in
// every translation unit that reaches this header (via ovms_peripherals.h).
// The oneshot driver supplies the same channel as adc_channel_t.
#include "esp_adc/adc_oneshot.h"
typedef adc_channel_t esp32adc_channel_t;
#else
#include <driver/adc.h>
typedef adc1_channel_t esp32adc_channel_t;
#endif

class esp32adc : public pcp, public InternalRamAllocated
  {
  public:
    // The ESP32 SAR ADC is fixed at 12 bit: the legacy width parameter had
    // no effect and has no oneshot equivalent, so it is not part of the API.
    esp32adc(const char* name, esp32adc_channel_t channel, adc_atten_t attn);
    virtual ~esp32adc();

  public:
    int read();

  protected:
    esp32adc_channel_t m_channel;
    adc_atten_t m_attn;
#if ESP_IDF_VERSION_MAJOR >= 5
    adc_oneshot_unit_handle_t m_adc_handle = NULL;
#endif
  };

#endif //#ifndef __ESP32ADC_H__
