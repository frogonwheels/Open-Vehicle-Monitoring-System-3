/*
;    Project:       Open Vehicle Monitor System
;    Date:          4th December 2026
;
;    Changes:
;    1.0  Initial release
;
;    (C) 2011       Michael Stegen / Stegen Electronics
;    (C) 2011-2026  Mark Webb-Johnson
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

// Mongoose 7.24 upstream runs all of its allocations (connection buffers,
// HTTP receive buffers, TLS contexts, ...) through the mg_calloc()/mg_free()
// wrappers when MG_ENABLE_CUSTOM_CALLOC is enabled. Route them into external
// RAM, as the old patched Mongoose (MG_LOCALS / MG_MALLOC overrides) did.

#include <stdlib.h>
#include "ovms_malloc.h"

void *mg_calloc(size_t count, size_t size)
  {
  if (count != 0 && size > (size_t) -1 / count)
    return NULL;  // overflow guard, as the upstream default implementation does
  return ExternalRamCalloc(count, size);
  }

void mg_free(void *ptr)
  {
  free(ptr);
  }
