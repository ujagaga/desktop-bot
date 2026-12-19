# MaxiBot plan

MaxiBot is a desk robot built on the WT9932P4-TINY (ESP32-P4) with an
ESP32-WROOM-32D as its Wi-Fi co-processor. It reuses the MiniBot voice
assistant (wake word, then a Gemini Live conversation through the gateway in
`server/conversation.py`), with the same server and scripts. MiniBot will be
retired, so the two robots do not have to differ in wake word or gateway
settings. It differs from MiniBot in these ways:

| | MiniBot | MaxiBot |
| --- | --- | --- |
| MCU | ESP32-S3 (Arduino) | ESP32-P4 (ESP-IDF 6.0) |
| Wi-Fi | built in | ESP32-WROOM over SPI (ESP-Hosted) |
| Power | Li-ion battery, charger, docking | continuous 5 V supply |
| Sleep | light sleep, tap / tilt / charger wake | none (idle state only) |
| Movement | two wheel motors | head: one pan servo, one tilt servo |
| LCD | 240x240, faces | 2.25" ST7789 76x284, sound graphics and text |
| IMU | QMI8658, taps, tilt sleep | MPU6050, precise angles (navigation later) |
| Camera | separate ESP32-CAM, UART link | OV5647 on the P4 itself |
| Wake word | "Hey Jarvis" | "Hey Jarvis" |

## Hardware

Wiring follows [Schematic.png](Schematic.png).

| Function | P4 pin | Other side |
| --- | ---: | --- |
| I2S BCLK | IO16 | all four INMP441 SCK, MAX98357A BCLK |
| I2S WS | IO17 | all four INMP441 WS, MAX98357A LRC |
| Mic data in A | IO18 | mic3 SD (L/R to GND, left) + mic4 SD (L/R to 3.3 V, right) |
| Mic data in B | IO19 | mic1 SD (L/R to GND, left) + mic2 SD (L/R to 3.3 V, right) |
| Speaker data out | IO21 | MAX98357A DIN |
| Amp enable | IO20 | MAX98357A SD |
| MPU6050 SCL / SDA / INT | IO15 / IO14 / IO13 | GY-521, AD0 to GND (0x68) |
| VL53L5CX SCL / SDA / INT / LPn | IO15 / IO14 / IO49 / IO48 | 8x8 zone ToF (0x29), same I2C bus as the MPU6050; INT optional |
| LCD SCL / SDA / RES / DC / CS / BL | IO5 / IO6 / IO9 / IO10 / IO11 / IO12 | ST7789; BL is active low (backlight on with IO12 low) |
| Tilt servo / Pan servo | IO28 / IO29 | SG90 signal |
| WROOM EN (reset) | IO22 | EN |
| SPI MOSI / MISO / SCLK / CS | IO23 / IO34 / IO33 / IO32 | GPIO23 / 19 / 18 / 5 |
| Handshake / Data ready | IO26 / IO27 | GPIO17 / GPIO16 |
| Camera | CSI connector | OV5647, MJPEG over Wi-Fi |
| IR LED / IR receiver | IO30 / IO31 | transistor base (or MOSFET gate) / TSOP38238 OUT |
| Camera IR LEDs enable | IO47 | AO3400 gate (high = LEDs allowed on) |

Power: MAX98357A, both servos and the WROOM run from the common 5 V supply.
The four INMP441, the MPU6050 and the LCD use 3.3 V. Servo current peaks are
the largest load, so the supply should give at least 2 A, with a bulk
capacitor near the servos.

Camera IR LEDs: the two 850 nm IR boards come powered through their screw
contacts from the camera (3.3 V from the CSI cable). They are separated from
the camera (nylon screws or insulated pads) and wired to their own 3.3 V
regulator fed from 5 V, never joined to the camera's 3.3 V. An AO3400
(logic-level N-MOSFET) switches their GND side: gate on IO47 through 100 Ω,
100 kΩ gate to GND so the LEDs stay off until the firmware enables them. The
photoresistor on each board still decides when they light in the dark; IO47
only allows or forces them off. Their current is not measured yet (rated 1 W
or 3 W each, up to about 1.8 A for both), so the regulator size and the
5 V supply margin depend on that measurement.

Microphones: four INMP441 in a square about 4-6 cm across, facing outward,
away from the speaker and servos. Each mic has its own 100 nF decoupling
capacitor. Two mics share each data line, one in the left slot and one in the
right. Mics 1 and 2 (IO19) can be left unpopulated and the robot works with
mics 3 and 4 on IO18 (one stereo line, left/right direction only).

Positions in the head (seen from above, camera = front), measured with
`tools/mic_map.py`: mic1 front-right, mic2 front-left, mic3 back-left, mic4
back-right. The front pair is line B (IO19), the back pair line A (IO18).

The WROOM firmware (`ESP32WROOM/`, ESP-Hosted SPI co-processor) already uses
handshake GPIO17 and data ready GPIO16, matching the schematic.

## What is copied from MiniBot

Each part is ported from Arduino to ESP-IDF, not copied file by file.

| MiniBot source | MaxiBot module | Change |
| --- | --- | --- |
| `audio.cpp` | `audio` | IDF `i2s_std`, 16 kHz, new pins: I2S0 master full duplex (speaker + stereo mic line A), I2S1 slave RX on the same BCLK/WS (stereo mic line B), lines aligned at start |
| `wake_word.cpp`, `libraries/microfrontend` | `wake_word` | same "hey_jarvis" model; microfrontend as a local component on esp-tflite-micro |
| `voice.cpp` | `voice` | `esp_websocket_client` instead of arduinoWebSockets; same protocol, chime, mute during playback, 8 s follow-up |
| `comms.cpp` command console | `cmd` | same line commands over USB-Serial-JTAG and HTTP (`GET /command?cmd=...`) |
| `wifi_connection.cpp`, relay device setup AP | `wifi` | `esp_wifi_remote` through ESP-Hosted; credentials in NVS; setup hotspot and page; mDNS name (`maxibot.local`) |
| `http_server.cpp` | `main`, `wifi`, `cmd` | port 80: setup page, `/jpg`, `/command`, `/audio.wav`; port 81: `/stream` |
| OTA check from GitHub | `ota` | P4 app only at first; WROOM updates stay manual |
| CAM snapshot at session start | `voice` | P4 sends its own JPEG frame (`{"type":"snapshot"}` + binary frame) |

Not copied: battery and charger code, sleep and wake logic, tap detection,
tilt sleep, wheel motors and drive page, docking, face bitmaps, CAM UART link.

## Display

The LCD does not show faces. Screens (done):

- **Idle and listening**: a flat line, also once Wi-Fi is connected (the IP
  is no longer shown; use `maxibot.local` or `wifi ip`).
- **Speaking**: a smooth wave (3 periods, tapered at the ends) across the full
  width, as tall as the reply's loudest sample of the last 50 ms, moving at
  20 fps. It returns to the flat line when the robot stops speaking.
- **Text**: Wi-Fi setup (AP name, password, address to open), OTA progress,
  voice errors, and gateway `display` messages. A clock or a name is drawn as
  one centered line at the largest font scale that fits.
- **Night lamp**: `lamp on` makes the screen white at full backlight (the saved
  `bl` level is kept) and nothing else draws until `lamp off`. Voice tools
  `light_on` and `light_off` call it.

The backlight is PWM: `bl <0-100>` sets it, saves it in NVS, and it is
restored at boot.

Gateway `display` messages with a `face` number have no face to show. MaxiBot
ignores the face and shows only the text, if any.

## Head

Two SG90 servos on LEDC PWM (50 Hz, 500-2500 us pulses): tilt on IO28, pan on
IO29. The full servo range is safe. The firmware moves smoothly toward a target
angle instead of jumping to it.

The head moves on its own:

- **Face the speaker.** (Done.) The four microphones give the direction of a
  voice (GCC-PHAT on the loudest speech-band windows of the last 1.5 s).
  After the wake word, the head pans toward the voice, unless the robot's own
  speaker played in that time or the voice is within 15 degrees of ahead
  (`dir last` shows the decision). The mics lie flat, so they give no tilt.
  Then the gateway, on the server, finds the face in camera frames and
  centers the head on it, pan and tilt, lighting the IR LEDs if the room is
  dark; only after that does the robot greet a known face by name or chime.
  The mics need their own openings: with the plastic cover on, sound reached
  all four through one path and the direction was meaningless.
- **Nod.** Small tilt movements while the user speaks (acknowledging) and
  while the robot replies.

The only spoken control is **follow an object**: a gateway tool (for example
"follow the cup") sends the object name to the robot, which then tracks that
object instead of faces until told to stop or the object is lost for a few
seconds. On-device detection only knows the classes its model was trained on
(for example the 80 COCO classes of esp-dl's YOLO11n), so the tool should
reject names outside that list.

Debug commands:

```text
head <pan> <tilt>       move to angles in degrees
head center
head auto <on|off>      enable or disable autonomous movement
```

## IMU

MPU6050 on I2C. Gyro bias calibration and NVS storage as in MiniBot, plus a
complementary filter (gyro with accelerometer correction) for pitch and roll.
Yaw comes from gyro integration only, so it drifts slowly. Navigation is not
planned yet. This module is only the angle source for it.

```text
gyro angle <x|y|z>
gyro rate <x|y|z>
gyro calibrate
```

## Distance sensor

One VL53L5CX (laser time-of-flight sensor) sits in the head next to the
camera, so it measures what the camera sees: the distance to a face, an
object being followed, or a wall. One reading gives 8x8 zones over about
45°x45° (63° diagonal) at up to 15 Hz, or 4x4 zones at up to 60 Hz. Range is
up to about 4 m (less on dark surfaces and in sunlight). One zone covers
about 5.6°, so the centre zones give the distance to a face without the
background behind it.

- The sensor needs an open hole or an IR-transparent window right at its
  lens, wide enough for the full field of view. Plastic or glass in front of
  it, or a casing edge inside the field of view, reflects the laser back
  into it.
- It shares the I2C bus with the MPU6050 (400 kHz). INT on IO49 is optional
  ("data ready"); without it the firmware polls.
- LPn on IO48: low disables the sensor's I2C interface and stops ranging
  (power down to save battery); low then high resets it if it hangs.
- At boot the firmware uploads the sensor firmware (about 86 KB) over I2C,
  which takes a few seconds at 400 kHz.
- Camera IR LEDs are switched off (IO47 low) during a scan.
- **Scan**: standing still, the head pans and tilts in steps and records an
  8x8 grid at each position. A 180° pan with tilt 0-90° in 30° steps is about
  21 readings, roughly 7-10 s with servo settling. Together with the gyro
  heading this finds walls, ceiling corners and doorways for navigation
  later.
- Obstacle sensors for driving belong on the base (its own ESP32), low and
  facing forward, because the head turns away when it looks at people.

```text
tof                     centre distance in mm
tof grid                8x8 distances in mm
tof scan [from] [to] [step]   pan the head, print angle and grid
```

## IR remote

The robot learns buttons from TV and air conditioner remotes and sends them
again.

Hardware:

- **Receiver**: TSOP38238 (or VS1838B) on 3.3 V, with 100 nF and about
  100 Ω on VCC. OUT goes to IO31. It removes the 38 kHz carrier, so the robot
  records only the mark and space timings.
- **Emitter**: one or two 940 nm LEDs (TSAL6200) in series from 5 V, switched
  by an NPN transistor (S8050 / 2N2222) or a logic-level MOSFET (AO3400) on
  IO30. The resistor is chosen for about 100-200 mA pulses. A GPIO alone gives
  only 1-2 m of range.
- The LED sits in the head, so the robot can pan toward the device before
  sending. The receiver faces forward. The casing needs IR windows for both.

Firmware (RMT peripheral):

- **Learn**: RMT RX records raw timings, with no protocol decoding, so any
  brand works. Air conditioner remotes send their whole state (200-450+
  pulses, sometimes 2-3 frames with 10-40 ms gaps), so RX uses DMA, and the
  capture ends only after a gap longer than about 100 ms.
- **Send**: RMT TX replays the timings with a 38 kHz carrier.
- One recording is one fixed state. For an air conditioner, "Cool 24 °C, fan
  auto" and "off" are separate recordings. Setting any temperature would need
  protocol decoding per brand, which is not planned.

Storage is on the server, not on the robot:

- After `ir learn <name>`, the robot uploads the code with
  `PUT /ir/<name>` (X-API-Key, JSON: carrier frequency, timings in µs, pan
  angle). Saving a name again replaces the code.
- `ir send <name>` downloads the code with `GET /ir/<name>`, pans the head to
  the saved angle and sends it.
- A gateway tool (for example "turn on the TV") looks up the name and sends
  the code to the robot in its device message, so the robot does not make a
  second request.
- `GET /ir` lists names; the server UI can list, rename and delete codes.

A code is a few KB of JSON. Without the server the robot cannot send codes.

```text
ir learn <name>         record the next remote press and upload it
ir send <name>          download and send
ir list
ir delete <name>
```

## Gateway changes

- MaxiBot uses the existing gateway as is (same `/conversation` WebSocket and
  API key as MiniBot). MiniBot will be retired, so no separate MaxiBot
  endpoints are needed; MaxiBot-only tools (follow object) are added to the
  same gateway.
- The `sleep` tool has no meaning for MaxiBot, since it does not sleep.

## Build phases

Each phase ends with something testable on the robot. Status as of
2026-12-19 is in brackets.

1. **Console and Wi-Fi.** ESP-Hosted host side on the P4, Wi-Fi station with
   NVS credentials, `wifi set/clear/ip/host`, USB-Serial-JTAG console, HTTP
   console. Test: `wifi ip` returns an address, the web console works.
   [Done: also setup hotspot and page, hotspot on/off button, `maxibot.local`,
   `GET /command`. No web console page yet.]
2. **LCD.** ST7789 driver (`esp_lcd`), text screen, status screen with IP.
   Wi-Fi setup AP with its credentials on screen when no network is saved.
   [Done.]
3. **Audio.** I2S full duplex, `audio test` (tone, record 2 s, play back).
   I2S1 is a clock slave on the BCLK/WS pins driven by I2S0, reading
   line B. If that does not work, use mics 3 and 4 only.
   The two controllers do not start recording on the same sample. Because
   they share one clock, the offset is a whole number of samples and stays
   fixed until the next start. At start (and after a DMA overflow), I2S1
   briefly reads line A through the GPIO matrix, the two copies of line A
   are cross-correlated to find the offset, and the earlier line drops that
   many frames. This needs no speaker. The two mics on the same line are
   always aligned.
   Then `audio dir` prints the voice direction.
   [Done: all four mics, `audio test`, `GET /audio.wav` (four channels;
   `raw=1` gives unclipped 32-bit samples, up to 40 s). The direction command
   is `dir [turn | last]` instead of `audio dir`.]
4. **Wake word.** microWakeWord with the MiniBot model, `ww` statistics
   command. [Done: a detection turns the head and starts a voice session.]
5. **Voice.** Gateway session, chime, playback, follow-up window, `voice ...`
   commands. Test: a full spoken conversation. [Done; gateway on Gecko,
   `ws://Gecko.local:8041/conversation`.]
6. **Sound graphics.** Level-following screens for listening and speaking.
   [Done for speaking; listening shows the flat line.]
7. **Head servos.** `head` commands, smooth motion, nodding.
   [Started: `head <pan> <tilt>`, `head center`, smooth motion. No nodding or
   `head auto` yet.]
8. **IMU.** MPU6050 angles and calibration. [Done.]
9. **Camera.** Camera running alongside Wi-Fi, snapshot at session start for
   face recognition on the server, face detection driving the head, then
   object following with a gateway tool.
   [Started: MJPEG at `http://maxibot.local:81/stream` and `/jpg`, quality
   with `?q=` (default 60). The USB UVC stream was removed. Measured about
   19-25 fps at 800x800 through the router, 35 fps (the camera's limit)
   over a direct hotspot link.]
10. **OTA.** GitHub firmware check for the P4.
    [Done. The board's USB is broken, so OTA is the only way to flash.]
    After each Wi-Fi connection, and on `ota check`, the robot reads
    `FIRMWARE_VERSION` from `ESP32P4/main/config.h` at the latest `main`
    commit and installs `ESP32P4/build/maxibot.bin` from the same commit if
    the version is higher. A new image confirms itself after 60 s; a crash
    before that rolls back to the previous one. To release: bump
    `FIRMWARE_VERSION`, run `tools/build_p4.sh`, and commit `config.h`
    together with `build/maxibot.bin`.
11. **IR remote.** RMT learn and send, `/ir` server endpoints, `ir ...`
    commands, then the gateway tool. Needs only phase 1 (and phase 7 for
    aiming), so it can move earlier.
12. **Distance sensor.** VL53L5CX driver (ST ULD), `tof` reading, then
    `tof scan` with the head servos. Needs phases 7 and 8.
