> **Warning**  
> This branch adds ESP-IDF v5 compatibility to OVMS 3. It is build-verified
> against **ESP-IDF v5.3.1** and is not yet recommended for production use
> without on-device validation on the target module.
>
> Status:
> * Builds cleanly with ESP-IDF v5.3.1 using CMake / `idf.py`. Older ESP-IDF
>   versions are still handled in the source (`ESP_IDF_VERSION` guards) but are
>   no longer exercised by CI.
> * Continuous integration builds the firmware against `espressif/idf:v5.5`
>   on pushes and pull requests.
> * Networking uses a single stack: **Mongoose 7.24** (un-patched upstream
>   `cesanta/mongoose`), replacing the previous Mongoose 6 fork. TLS runs on
>   **mbedTLS** through Mongoose (`MG_TLS_MBED`).
> * MQTT 3.1.1 remains the default for `ovms_server_v3`. **MQTT 5** is opt-in
>   (`config set server.v3 mqtt5 yes`) and negotiates topic aliases from the
>   broker's `TOPIC_ALIAS_MAXIMUM` in the CONNACK.
> * ESP-IDF 5 ADC reads use `adc_oneshot`; the legacy `adc1_config_*` path is
>   kept for ESP-IDF < 5.
> * Task stack usage reporting is reimplemented for ESP-IDF 5 (the OVMS fork's
>   `pxStackBase` encoding is not available in upstream ESP-IDF).
> * `wolfSSL` is updated to `v5.9.4-stable` and `wolfSSH` to `v1.6.0-stable`
>   (submodules under `vehicle/OVMS.V3/components/`), used by the SSH console.
> * `zlib` is updated to upstream `v1.4` (madler/zlib) and `libzip` to upstream
>   `v1.12.1` (nih-at/libzip). The former OVMS forks are dropped; OVMS-specific
>   bits live in `vehicle/OVMS.V3/components/zip/`. zlib's ESP32 PSRAM allocator
>   is `src/zalloc_esp.c` (compiled with `-DMY_ZCALLOC`); libzip's dropped
>   mbedTLS crypto backend is re-created in `src/zip_crypto_mbedtls.c`, keeping
>   the single mbedTLS stack, with a 2-line additive patch applied to upstream
>   `zip_crypto.h` at configure time (`patches/zip_crypto_mbedtls.patch`).
>
> Known limitations:
> * The OVMS crash handler (`xt_set_error_handler_callback`) and the trigger-task
>   list in the task-watchdog panic dump (`esp_task_wdt_get_trigger_tasknames`)
>   were specific to the OVMS ESP-IDF fork and are unavailable on upstream
>   ESP-IDF >= 4; the WDT panic dump records `(unavailable)` for the task list.
> * MQTT 5 topic aliasing is validated end-to-end under QEMU against a real
>   broker (mosquitto 2.0.18): level-5 CONNECT, `TOPIC_ALIAS_MAXIMUM`
>   negotiation, alias registration and reuse with empty topics, fall-back to
>   plain topics once the broker's alias capacity is used up, and a QoS 1
>   notification with PUBACK. The MQTT 3.1.1 default is regression-tested the
>   same way (level-4 CONNECT, no properties, no aliases). mTLS client
>   certificate authentication for `server.v3` and the HTTPS webserver listener
>   are validated the same way (EC P-256 PKI, ~12 s handshake under TCG,
>   clean rejection and recovery paths, `alert unknown ca` / `alert bad
>   certificate` on the module side for untrusted or mismatched server
>   certificates). The SD-card firmware update path is build-tested and still
>   needs validation.
> * QEMU builds use a fixed 12.8 V ADC reading, skip the SW2 input and have no
>   CAN buses. A simulated-peripheral layer is a future TODO: configurable ADC
>   voltage, a virtual CAN bus driven by the existing `can <bus> rx ...`
>   command, and SW2/GPIO injection.
>
> Compatibility with the OVMS 3.3 (ESP-IDF 3.x) branch is kept where practical,
> but changes are primarily tested on ESP-IDF 5.

Instructions for ESP-IDF v5.5:
* Install ESP-IDF v5.5 and make sure the toolchain works, following the
  [ESP-IDF v5.x getting started guide](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32/get-started/index.html).
* Initialise the submodules: `git submodule update --init --recursive`.
* Build as usual (`idf.py build`, etc.). ESP-IDF v5.3.1 also builds; v5.5 is
  the current baseline.

Boot testing under QEMU:
* `support/qemu-net.sh` (in the project tree, `vehicle/OVMS.V3/`) boots the
  module under QEMU with the console services reachable from the host (SSH on
  `127.0.0.1:2222`, telnet on `:2323`, the web UI on `:8080`, HTTPS on `:8443`
  once a webserver certificate is installed); the serial console stays
  interactive on stdio.
* A reusable integration-test harness (MQTT 5 / 3.1.1, mTLS, HTTPS) lives in
  `vehicle/OVMS.V3/tests/` — it drives a module over a QEMU chardev or a
  physical device's USB console; see `tests/README.md`.
* The firmware boots to the `OVMS#` console under the Espressif QEMU fork
  **9.2.2 or newer** ([espressif/qemu releases](https://github.com/espressif/qemu/releases)).
  The QEMU 8.0.0 build bundled with ESP-IDF 5.3.1 cannot run it: it resets
  `CPENABLE` with the FPU disabled (aborting on the first floating-point
  instruction before the scheduler starts) and returns zeros for APP-CPU
  reads of PSRAM.
* `idf.py qemu` boots the module once a QEMU >= 9.2.2 binary is on the PATH.
  Use the Espressif QEMU release **`esp-develop-9.2.2-20261109` or newer**:
  its ESP32 fixes (interrupt matrix, TCG threads, CPENABLE) are required for
  flash writes to work - the build still pinned by the IDF v5.5 on-request
  tool (`esp_develop_9.2.2_20260417`) fails the store partition's
  wear-levelling format. `tests/probe_qemu.sh [binary]` checks any build in
  about a minute. The first boot on a blank store reformats the FAT
  partition (this takes a few seconds); the events task exempts that from
  its queue timeout, as it does for OTA flash jobs.
* QEMU does not emulate the WiFi MAC, so `CONFIG_OVMS_COMP_WIFI` is disabled
  in QEMU builds: enabling it would panic (`LoadStorePIFAddrError`) and reboot
  the module while probing the PHY. Use the openeth interface instead. The
  MCP2515 CAN buses report absent, as expected without the hardware attached.
* Flash writes are slow under emulation: the wear-levelling/FAT store sits on
  emulated flash, and each erase/program suspends the cache on both cores for
  seconds under TCG. A single `config set` takes ~7 s and a web-form save
  ~15 s, so the web UI request timeout is raised to 30 s; prefer the console
  for bulk configuration (the test harness drives it that way). This also
  explains any `Duktape: event handling ... took` / websocket queue overflow
  warnings seen while a save is in flight - every task stalls with the cache
  during the write, on hardware the same pause is milliseconds.
* Do not leave host clients (a browser tab, any scripted poller) connecting
  to the forwarded ports while a QEMU instance boots: slirp delivers their
  queued frames the moment the emulated MAC enables RX, and a frame landing
  in the window where lwIP's `netif_add()` has cleared the netif client data
  (before ESP-IDF reinstalls the `esp_netif` pointer) crashes the module -
  `Guru Meditation: LoadProhibited` in `esp_netif_free_rx_buffer`. This is
  an upstream ESP-IDF bug (it requires `CONFIG_LWIP_PPP_SUPPORT=y`, enabled
  here for cellular support; PPP-less builds use `netif->state` for the
  lookup and are immune), not an OVMS defect, and it cannot occur on
  hardware, where PHY negotiation delays the first frame well past netif
  bring-up. On a crash the module reboots and normally comes up once the
  host client is gone. `tests/openeth_boot_race_repro.sh` reproduces it
  deliberately, for esp-idf issue reports or checking an IDF update.
* The emulated ESP32 never completes SAR ADC conversions. Under
  `CONFIG_OVMS_QEMU_OPENETH` the 12 V monitor reports a nominal 12.8 V instead
  of calling `adc_oneshot_read()`, which would busy-wait forever in the
  housekeeping timer and starve both cores. The same option also skips the SW2
  factory-reset watch (GPIO0 floats low in QEMU) and uses a fixed, well-known
  RSA test host key: RSA-2048 key generation is CPU-bound and takes minutes
  under TCG, which does not model the ESP32 MPI accelerator. None of these
  workarounds are compiled into firmware for real hardware.
* The console is interactive over the serial port and, with host forwarding,
  over telnet and SSH, e.g.:
  `-nic user,model=open_eth,hostfwd=tcp:127.0.0.1:2222-:22,hostfwd=tcp:127.0.0.1:2223-:23`
  then `ssh -p 2222 ovms@127.0.0.1` (any password while none is configured) or
  `telnet 127.0.0.1 2223`. Use `?` to list the root commands.

---

# Open-Vehicle-Monitoring-System-3 (OVMS3)

![OVMS3 module](docs/source/userguide/ovms-intro.jpg)


## Introduction

The OVMS is an **all open source** vehicle remote monitoring, diagnosis and control system.

The system provides **live monitoring** of vehicle metrics like state of charge, temperatures, tyre pressures 
and diagnostic fault conditions. It will **alert** you about critical conditions and events like a charge 
abort, battery cell failure or potential theft. Depending on the vehicle integration it allows you to **take 
control** over the charge process, climate control, tuning parameters of the engine and more. OVMS developers 
are enthusiasts trying hard to provide as **detailed information** about the internals of a vehicle as 
possible.

While most new vehicles now include some kind of remote control system, very few allow deep insight, some will 
not work in all regions and none will give you **control over your personal data**. The OVMS fills that gap, 
and also enables you to add all these features to existing vehicles of any kind.

The OVMS can also be used for **fleet monitoring**. It allows a fleet manager to not only track the vehicle 
locations but also to monitor the vehicle's vitals, remotely check for fault conditions, offer services like 
automatic preheating for users and take active control in case of abusive use. As the system is open source 
and fully scriptable, it can easily integrate custom access and control systems.

For **developers and technicians**, the OVMS includes a range of CAN tools including multiple logging 
formats, a configurable OBD2 translator, a DBC decoder, a reverse engineering toolkit and a CANopen client. 
The module provides SSH access and WebSocket streaming and can stream and inject CAN frames via TCP. Both the 
module and the web frontend can be customized by plugins. The module has three builtin CAN buses and [can be 
extended by a fourth one](https://github.com/mjuhanne/OVMS-SWCAN).

The **OVMS base component** is a small hardware module that connects to the vehicle **OBD2** 
port. The standard kit in the current version 3.3 includes a **2G/3G/4G modem** to provide cellular 
connectivity and **GPS**. This standard kit has been **FCC certified** and **CE certified**.

The module provides a **built-in Web App** user interface and remote control via native cellphone Apps 
available for **Android** and **iOS**. It integrates into home/process automation systems via **MQTT** and 
provides data logging to SD card and to a server.


## Warning

![Warning](docs/source/userguide/warning_sm.png)

**USE AT OWN RISK!**

The OVMS is a **HOBBYIST PROJECT**, not a commercial product. It was designed by enthusiasts for enthusiasts. 
Becoming a user means becoming part of the **project community**, not becoming a customer. Most vehicle features 
are based on **reverse engineering** rather than OEM documentation, so no compliance with any OEM requirements 
can be guaranteed. **Installing the module may damage your vehicle and void your vehicle warranty**. 
Installation and use of this module **requires some technical knowledge**, and if you don't have that we 
recommend you contact other users in your area to ask for assistance.

THE SYSTEM IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO 
THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE 
AUTHORS, COPYRIGHT HOLDERS, SERVICE OR HARDWARE PROVIDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, 
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SYSTEM OR 
THE USE OR OTHER DEALINGS IN THE SYSTEM.


## Vehicle Support

- _Native Integration_
  - [BMW i3 / i3s](https://docs.openvehicles.com/en/latest/components/vehicle_bmwi3/docs/index.html)
  - [BYD Atto 3](https://docs.openvehicles.com/en/latest/components/vehicle_byd_atto3/docs/index.html)
  - [Cadillac 2nd gen CTS](https://docs.openvehicles.com/en/latest/components/vehicle_cadillac_c2_cts/docs/index.html)
  - [Cadillac CT5](https://docs.openvehicles.com/en/latest/components/vehicle_cadillac_ct5/docs/index.html)
  - [Chevrolet Bolt EV / Opel Ampera-e](https://docs.openvehicles.com/en/latest/components/vehicle_boltev/docs/index.html)
  - [Chevrolet C6 Corvette](https://docs.openvehicles.com/en/latest/components/vehicle_chevrolet_c6_corvette/docs/index.html)
  - Chevrolet Volt / Opel Ampera
  - [Energica motorbikes](https://docs.openvehicles.com/en/latest/components/vehicle_energica/docs/index.html)
  - [Fiat 500e](https://docs.openvehicles.com/en/latest/components/vehicle_fiat500/docs/index.html)
  - [Fiat e-Doblo](https://docs.openvehicles.com/en/latest/components/vehicle_fiatedoblo/docs/index.html)
  - [Hyundai Ioniq vFL](https://docs.openvehicles.com/en/latest/components/vehicle_hyundai_ioniqvfl/docs/index.html)
  - [Hyundai Ioniq 5](https://docs.openvehicles.com/en/latest/components/vehicle_hyundai_ioniq5/docs/index.html)
  - [Jaguar Ipace](https://docs.openvehicles.com/en/latest/components/vehicle_jaguaripace/docs/index.html)
  - [Kia e-Niro / Hyundai Kona / Hyundai Ioniq FL](https://docs.openvehicles.com/en/latest/components/vehicle_kianiroev/docs/index.html)
  - [Kia Soul EV](https://docs.openvehicles.com/en/latest/components/vehicle_kiasoulev/docs/index.html)
  - Livan Maple 60s
  - [Maxus eDeliver 3](https://docs.openvehicles.com/en/latest/components/vehicle_maxus_edeliver3/docs/index.html)
  - [Maxus Euniq 5 6-seats](https://docs.openvehicles.com/en/latest/components/vehicle_maxus_euniq56/docs/index.html)
  - Maxus Euniq 6
  - [Maxus T90 EV](https://docs.openvehicles.com/en/latest/components/vehicle_maxus_t90/docs/index.html)
  - [Mercedes-Benz B250E](https://docs.openvehicles.com/en/latest/components/vehicle_mercedesb250e/docs/index.html)
  - [MG EV](https://docs.openvehicles.com/en/latest/components/vehicle_mgev/docs/index.html)
  - [Mini Cooper SE](https://docs.openvehicles.com/en/latest/components/vehicle_minise/docs/index.html)
  - [Mitsubishi Trio (i-MiEV et al)](https://docs.openvehicles.com/en/latest/components/vehicle_mitsubishi/docs/index.html)
  - [Nissan Leaf / e-NV200](https://docs.openvehicles.com/en/latest/components/vehicle_nissanleaf/docs/index.html)
  - [NIU MQi GT EVO / GT 100](https://docs.openvehicles.com/en/latest/components/vehicle_niu_gtevo/docs/index.html)
  - [Renault Twizy](https://docs.openvehicles.com/en/latest/components/vehicle_renaulttwizy/docs/index.html)
  - [Renault Zoe / Kangoo](https://docs.openvehicles.com/en/latest/components/vehicle_renaultzoe/docs/index.html)
  - [Renault Zoe Phase 2](https://docs.openvehicles.com/en/latest/components/vehicle_renaultzoe_ph2/docs/index.html)
  - [Smart ED Gen.3](https://docs.openvehicles.com/en/latest/components/vehicle_smarted/docs/index.html)
  - [Smart ED/EQ Gen.4 (453)](https://docs.openvehicles.com/en/latest/components/vehicle_smarteq/docs/index.html)
  - [Subaru Solterra](https://docs.openvehicles.com/en/latest/components/vehicle_subaru_solterra/docs/index.html)
  - [Tesla Model S](https://docs.openvehicles.com/en/latest/components/vehicle_teslamodels/docs/index.html)
  - [Tesla Roadster](https://docs.openvehicles.com/en/latest/components/vehicle_teslaroadster/docs/index.html)
  - Think City
  - [Toyota bZ4X](https://docs.openvehicles.com/en/latest/components/vehicle_toyota_bz4x/docs/index.html)
  - [Toyota RAV4 EV](https://docs.openvehicles.com/en/latest/components/vehicle_toyotarav4ev/docs/index.html)
  - [VW e-Golf](https://docs.openvehicles.com/en/latest/components/vehicle_vwegolf/docs/index.html)
  - [VW e-Up / Skoda Citigo / Seat Mii](https://docs.openvehicles.com/en/latest/components/vehicle_vweup/docs/index.html)
- _General Support_
  - [DBC File Based](https://docs.openvehicles.com/en/latest/components/vehicle_dbc/docs/index.html)
  - [GPS Tracking](https://docs.openvehicles.com/en/latest/components/vehicle_track/docs/index.html)
  - [OBD-II Standard](https://docs.openvehicles.com/en/latest/components/vehicle_obdii/docs/index.html)
  - [Toyota e-TNGA platform](https://docs.openvehicles.com/en/latest/components/vehicle_toyota_etnga/docs/index.html)
  - Zeva BMS
  - [ZombieVerter VCU](https://docs.openvehicles.com/en/latest/components/vehicle_zombie_vcu/docs/index.html)


## Links

- _User Resources_
  - [History of Changes](https://raw.githubusercontent.com/openvehicles/Open-Vehicle-Monitoring-System-3/refs/heads/master/vehicle/OVMS.V3/changes.txt) affecting user level features & interfaces
  - _User and Developer Guides: (hint: version selection in left menu at the bottom)_
    - [Stable release (OTA version "main")](https://docs.openvehicles.com/en/stable/)
    - [Latest nightly build (OTA version "edge")](https://docs.openvehicles.com/en/latest/)
  - [User Support Forum](https://www.openvehicles.com/forum)
  - [Android App](https://play.google.com/store/apps/details?id=com.openvehicles.OVMS&hl=en_US) [APK file](https://github.com/openvehicles/Open-Vehicle-Android/tree/master/release)
  - [iOS App](https://apps.apple.com/us/app/open-vehicles/id490098531)
  - [Home Assistant integration](https://github.com/enoch85/ovms-home-assistant)
- _Distributors_
  - _Original Design_
    - [Medlock & Sons (North America)](https://medlockandsons.com/product/ovms-v3/)
    - [OpenEnergyMonitor (UK/Europe)](https://shop.openenergymonitor.com/ovms/)
  - _Customized Versions_
    - [Optimized compact casing not only for Smart ED/EQ (Germany/Europe)](https://www.smart-emotion.de/shop/product/75-ovms-independent-app/) -- **Att**: this version only supports the first two CAN buses, CAN3 and SWCAN are not supported!
- _Servers_
  - [Asia-Pacific](https://www.openvehicles.com/)
  - [Germany/Europe](https://dexters-web.de/)
- _Developers_
  - [Developer Guide](https://docs.google.com/document/d/1q5M9Lb5jzQhJzPMnkMKwy4Es5YK12ACQejX_NWEixr0)
  - [Developer Mailing List](https://lists.openvehicles.com/mailman3/lists/ovmsdev.lists.openvehicles.com/)
      & [Archive](https://lists.openvehicles.com/archives/list/ovmsdev@lists.openvehicles.com/)
  - [Server Source](https://github.com/openvehicles/Open-Vehicle-Server)
  - [Android App Source](https://github.com/openvehicles/Open-Vehicle-Android)
  - [iOS App Source](https://github.com/openvehicles/Open-Vehicle-iOS)


## Hardware

![OVMS3 module](docs/source/userguide/slide-image-2.jpg)

- [Module Schematics and PCB Layouts](https://github.com/openvehicles/Open-Vehicle-Monitoring-System-3/tree/master/vehicle/hardware)  

- **Base Module (v3.0-3.3)**
  - Black injection-moulded plastic enclosure, approximately 99x73x29 mm excl. plugs
  - ESP32 WROVER processor (16MB flash, 4MB SPI RAM, 520KB SRAM, dual core 160/240MHz Xtensa LX6 processor)
  - WIFI 802.11 b/g/n
  - Bluetooth v4.2 BR/EDR and BLE
  - 3x CAN buses
  - 1x Micro USB connector (for flash download and serial console)
  - 1x Micro SD card slot
  - 1x Internal expansion slot
  - 8x EGPIO, 2x GPIO
  - 1x GSM antenna connector
  - 1x GPS antenna connector
  - 1x DB9 vehicle connector
  - 1x DB26 expansion connector
- **Modem Module v3.0-3.2**
  - US edition is SIM5360A (Dual-Band UMTS/HSPA+ 850/1900MHz, Quad-Band GSM/GPRS/EDGE 850/900/1800/1900MHz)
  - EU edition is SIM5360J(E) (Dual-Band UMTS/HSPA+ 900/2100MHz, Quad-Band GSM/GPRS/EDGE 850/900/1800/1900MHz)
  - 3G (EV-DO/HSPA+) dual band modem
  - Includes 2G (GSM/GPRS) and 2.5G (EDGE) quad band
  - GPS/GNSS
  - Nano (4FF) SIM slot
  - HOLOGRAM.IO nano sim included (can be exchanged if necessary)
- **Modem Module v3.3**
  - World edition: SIM7600G (Multi-Band LTE-FDD/LTE-TDD/HSPA+ and GSM/GPRS/EDGE)
  - 4G (LTE-FDD/LTE-TDD) multi band modem
  - Includes 3G (EV-DO/HSPA+), 2G (GSM/GPRS) and 2.5G (EDGE) quad band
  - GPS/GNSS
  - Nano (4FF) SIM slot
  - HOLOGRAM.IO nano sim included (can be exchanged if necessary)


### Extensions

The external DB26 DIAG connector provides access to the three CAN buses and offers some free extension ports. 
The internal PCB expansion connector allows stacked additions of further modules and serves for routing GPIO 
ports to the external DIAG connector. See schematics for details.

A very nice first extension module has been developed by Marko Juhanne: 
[OVMS-SWCAN](https://github.com/mjuhanne/OVMS-SWCAN)

If you plan on developing a hardware extension or just want to do some custom adaptations, have a look at our 
prototyping PCB kit. It's available in packs of 3 PCBs and includes headers and mounting material:

![OVMS-tailored prototyping PCB](docs/source/userguide/prototyping-pcb.jpg)

If the kit isn't available at the distributors, please contact Mark Webb-Johnson <mark@webb-johnson.net>.


## Development and Contributions

**New developers are very welcome on any part of the system, and we will gladly provide any help needed to
get started.**

The purpose of this project is to get the community of vehicle hackers and enthusiasts to be able to expand 
the project. We can't do it all, and there is so much to do. What we are doing is providing an affordable and 
flexible base that the community can work on and extend.

Everything is open, and APIs are public. Other car modules can talk to the server, and other Apps can show the 
status and control the car. This is a foundation that others hopefully will interface to and and build upon.

**If you'd like to contribute, accept our code of conduct:**

- Introduce yourself on the developer mailing list
- Be kind & polite
- Understand the framework concepts
- Ask if you need help
- Present your plans if in doubt
- Write decent code
- If you extend modules, stick to their code style
- Write brief but descriptive commit comments
- Add user level descriptions to the change history
- Provide documentation in the user guide
- Include manufacturer warnings and warranty exclusions that may apply upfront in the user guide
- Use pull requests to submit your code for inclusion


**"Vibe" submissions will be rejected and closed without comment.**

**If** using "AI" tools, it is *your* responsibility to validate all "AI" output you decide to include in your 
submission, or decide to base your work or suggestions on, *prior to* the publication.

Submitting unvalidated "AI" output is a waste of our time and an insult to our dedication to the Open Source 
idea of sharing knowledge and helping each other to grow.

Don't fall for the hype. Generative "AI" does not understand or reason. It produces output that *looks* similar 
to answers to comparable questions it was trained with.

LLM learn patterns and correlations, not reasoning or causalities. *If* (!) given enough training material, 
and *if* (!) given enough context memory to hold all relevant aspects, the output *may* be useful to get an 
*idea* about an issue. Not less, not more.

As of 2025/2026 no currently available "AI" tool is capable of producing factually correct or consistent code, 
fault analysis or even documentation for the OVMS framework. Current "AI" tools do not even get the most basic 
function call analysis right, let alone code generation for complex custom environments like this.

Still none of the current AI tools will inform you about its limitations and cease to perform an order it cannot 
fulfill. They will rather produce something that looks like a professional and plausible result, that on closer 
inspection then turns out to be complete nonsense.

Examples:
- [AI not understanding STL containers or OVMS event processing](https://github.com/openvehicles/Open-Vehicle-Monitoring-System-3/pull/1294)
- [AI not understanding code coverage and suggesting model change to fix view issue](https://github.com/openvehicles/Open-Vehicle-Monitoring-System-3/pull/1296)
- [AI not understanding string buffer allocation](https://github.com/openvehicles/Open-Vehicle-Monitoring-System-3/pull/1402)


**A note on pull requests:**

Pull requests shall focus on one specific issue / feature / vehicle at a time and shall only mix 
vehicle specific changes with framework changes if they depend on each other. If changes are not 
or only loosely related, split them into multiple PRs (just as you would do with commits).

Usage hint: create a branch for each pull request, include only those commits in that branch (by 
cherry-picking if necessary) that shall be included in the pull request. That way you can push 
further commits to that branch, Github will automatically add them to an open pull request.


## Donations

The OVMS is a non-profit community project. Hardware production and service can normally be financed by sales, 
but some things (e.g. prototype development and certifications) need extra money. To help the project, you can 
make a donation on the OVMS website: https://www.openvehicles.com/forum

Please also consider supporting the vehicle developers directly. Check out their web sites and support
addresses for their respective donation channels.

**Thank you!**


## License

The project includes some third party libraries and components to which their respective licenses
apply, see component sources for details.

The project itself is published under the MIT license:

Copyright (c) 2011-2020 Open Vehicles

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

Software which uses other licenses will be annotated appropriately.
