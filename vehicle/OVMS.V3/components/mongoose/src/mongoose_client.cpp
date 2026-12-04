/*
;    Project:       Open Vehicle Monitor System
;    Date:          18th January 2026
;
;    Changes:
;    1.0  Initial release
;
;    (C) 2011       Michael Stegen / Stegen Electronics
;    (C) 2011-2026  Mark Webb-Johnson
;    (C) 2011        Sonny Chen @ EPRO/DX
;    (C) 2026       Michael Balzer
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

#include "mongoose_client.h"

OvmsRecMutex MongooseClient::m_mongoose_mutex __attribute__ ((init_priority (500)));
// Note: init priority may be adjusted if needed, just needs to be lower than any sub class

#if MG_VERSION_NUMBER >= MG_VERSION_VAL(7, 0, 0)
void MongooseClient::mg_mgr_init(struct mg_mgr *mgr)
  {
  auto lock = MongooseLock();
  ::mg_mgr_init(mgr);
  }
#else /* MG_VERSION_NUMBER */
void MongooseClient::mg_mgr_init(struct mg_mgr *mgr, void *user_data)
  {
  auto lock = MongooseLock();
  ::mg_mgr_init(mgr, user_data);
  }
#endif /* MG_VERSION_NUMBER */

void MongooseClient::mg_mgr_free(struct mg_mgr *mgr)
  {
  auto lock = MongooseLock();
  ::mg_mgr_free(mgr);
  }

time_t MongooseClient::mg_mgr_poll(struct mg_mgr *mgr, int milli)
  {
  auto lock = MongooseLock();
#if MG_VERSION_NUMBER >= MG_VERSION_VAL(7, 0, 0)
  // Mongoose 7 mg_mgr_poll() delivers events directly and has no return value:
  ::mg_mgr_poll(mgr, milli);
  return time(NULL);
#else /* MG_VERSION_NUMBER */
  return ::mg_mgr_poll(mgr, milli);
#endif /* MG_VERSION_NUMBER */
  }
