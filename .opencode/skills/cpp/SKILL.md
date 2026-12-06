---
name: C++ Development
description: C++ guidance for OVMS/ESP-IDF work, including why static local variables and buffers must be avoided
---

# C++ guidance

Applies to the C++ sources under `vehicle/OVMS.V3/` and its components.

## Avoid static local variables and buffers

Do not use `static` local variables or `static` local buffers unless there is a
clear, documented reason. They keep state across calls, break re-entrancy, and
have repeatedly caused lifetime and ownership bugs.

Concrete example: a QEMU RX shim passed one `static uint8_t buf[1600]` to
`esp_netif_receive()`. lwIP took ownership and later freed the buffer through
`eth_l2_free()` → `free()`, which aborted the module with
`free() target pointer is outside heap areas`. The same buffer was also
reused while lwIP could still reference it, corrupting packets.

They almost always end badly. Prefer:

- ordinary local variables for short-lived scratch data,
- class or struct members for state that must persist, or
- explicit allocation with clear ownership.

If a static local really is required (a fixed lookup table or a
hardware-mandated singleton, for example), make it deliberate, document why,
and keep it immutable or protected against concurrent access.

## Buffers and ownership

When passing a buffer to an API that may take ownership, start from
`malloc`/`new` (or the allocator the API frees with), transfer ownership
explicitly, and never reuse or free it afterwards. A stack or static buffer
must not escape into an ownership-taking call.
