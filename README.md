# SPARC

<img width="485" height="400" alt="SPARC" src="https://github.com/user-attachments/assets/b5467583-4feb-4fdb-be22-021c79f3054c" />

SPARC (Spotify Proximity and Remote Control) is a gesture controller for music. You wave your hand over it to skip a song, pause, or change the volume. We built it for when grabbing your phone is annoying or unsafe, mostly for changing music while driving.

It's an ESP32 on a PCB we designed, with a time-of-flight distance sensor, an 8-LED strip and a LiPo battery, inside a 3D-printed case.

## How it works

SPARC pairs over Bluetooth Low Energy as a media remote, the same kind of device as the buttons on a pair of headphones. Each gesture sends a normal media key to your phone or computer, which passes it to whatever is playing. So there's no app, no Spotify login and no Premium, and it works with any music or video app, even with the phone locked in your pocket.

It never presents itself as a keyboard, which most ESP32 HID libraries do. iOS hides the on-screen keyboard while a keyboard is connected, so you couldn't type anything with those.

## Gestures

The sensor points up. Your hand counts once it's between about 2 cm and 30 cm above it.

- **One pass** (in and out): next track, about 0.8 s later in case a second pass is coming.
- **Two quick passes:** previous track.
- **Hold still:** play/pause.
- **One pass, then hold:** volume mode. Where your hand stops becomes the middle. Move up to raise the volume and down to lower it. It keeps stepping while you're off-center. Pull your hand out to leave.
- **Keep holding for about 1.5 s:** toggles scroll mode. In scroll mode, next and previous swipe through Instagram Reels and YouTube Shorts, and a hold taps the screen. The strip blinks green when it turns on and orange when it turns off.

If something sits still within a meter of the sensor for five seconds, like a car roof or a shelf, SPARC treats it as a back wall and ends the zone a bit short of it.

The LED strip animates each gesture and turns purple in volume mode. On an iPhone it also shows the song's progress between gestures.

## Hardware

- ESP32-WROOM-32 module soldered straight onto the board, no devboard
- VL53L0X time-of-flight sensor over I2C
- 8-LED WS2812B strip and a status LED
- Single-cell LiPo, TP4056 charger, AP2112K 3.3 V regulator
- Power switch, Reset and BOOT buttons, and a 4-pin header for a CP2102 USB-serial adapter

The boards are in `pcb/`: `v1/` and `v2/` are KiCad, and `v3/` is a redesign we're working on in Altium. `pcb/v2/` also has the STEP model and `sparc_pcb_v2_gerbers.zip`, the exact files we sent to the fab. The case is `enclosure/SPARC_Base.stl` and `enclosure/SPARC_Lid.stl`.

## Flashing

The firmware is `sketch_esp_hid_v2/sketch_esp_hid_v2.ino`. You need the ESP32 Arduino core and three libraries: NimBLE-Arduino, Adafruit_VL53L0X and FastLED.

Set `BOARD` at the top of the sketch first (`2` for PCB v2, `1` for v1, `0` for the old perfboard). The wrong value still compiles, but the sensor and LEDs stay dead.

Turn the power switch on (the CP2102 doesn't power the board), plug the adapter into the header, hold BOOT, tap Reset, then:

```bash
arduino-cli compile --fqbn esp32:esp32:esp32 --port /dev/cu.usbserial-0001 --upload sketch_esp_hid_v2
```

Then pair "SPARC" in your Bluetooth settings. It stops advertising while it's connected, so disconnect it from one device before pairing it with another.

PCB v1 can't be flashed this way. Its buttons are miswired, so you need a jumper wire instead. See `pcb/v1/PCB_V1_NOTES.md`.

## Repo layout

- `sketch_esp_hid_v2/`: current firmware
- `sketch_esp_hid_v1/`: first HID firmware, which split the zone into a near half for tracks and a far half for volume
- `pcb/`, `enclosure/`: board designs and case
- `retired/`: everything from before the HID rewrite, kept for reference (the Python desktop app and its ESP32 firmware, plus the wired, Uno and Nano builds)

## History, and what went wrong along the way

**June: a breadboard and a Python script.** SPARC started as an Arduino Uno and an HC-SR04 ultrasonic sensor on a breadboard, plugged into a laptop over USB. A Python script read gestures off the serial port and called the Spotify Web API. Our first idea, mapping hand distance straight to volume, never worked because the readings jumped around too much. After a day of patching it we switched to counting passes and holds, which is still how SPARC works. We also leaked our Spotify tokens in the first few commits and had to move them into a gitignored `.env` and scrub the history.

**Going wireless.** Next was an HC-05 Bluetooth module so the thing didn't have to be plugged in. Getting macOS to pair with it and keep the serial port open took a lot of trial and error. We also turned the script into a macOS app with a status screen, so nobody had to run Python from a terminal.

**July: perfboard, Nano, then ESP32.** To get it off the breadboard we soldered everything onto perfboard, first around an Arduino Nano and then an ESP32, which has Bluetooth built in so the HC-05 could go. This is where soldering became most of the work. A lot of "the code is broken" turned out to be a cold joint, a bridge between two pads, or a wire that looked attached and wasn't. We spent a lot of time going over boards with a multimeter, checking continuity pin by pin against the wiring, checking for shorts between 3.3 V and ground, and measuring rails, before blaming the firmware.

The ESP32 had its own Bluetooth problem: after every power cycle macOS never reconnected, and the only fix was forgetting the device and pairing it again. Automating that made things worse, so we lived with it.

We also swapped the ultrasonic sensor for a VL53L0X time-of-flight sensor, which caused problems of its own. On a cold power-up the sensor was still booting when the ESP32 first talked to it, and that failure hung `setup()` before Bluetooth started, so the board looked completely dead. Now it retries five times and starts Bluetooth either way. Quick waves also slipped between sensor readings until we shortened the sensor's timing budget to 20 ms.

**August: dropping Spotify.** The Spotify API turned into a wall. In February 2026 Spotify capped Development Mode apps at five users and started requiring the developer to have Premium, and extended quota has only been open to organizations since May 2025, so we had no way to apply. We dropped the API and the desktop app and rewrote the firmware as a Bluetooth LE media remote. That got rid of the user cap, the Premium requirement and the app, and it made iPhone support possible, since iOS never allowed the Bluetooth serial connection the old app depended on.

**PCB v1 and the jumper wire.** Then we designed our own PCB, with the ESP32 module soldered directly on. The first board flashed twice and then never again, on any computer or driver, even though the same USB adapter worked fine on a devboard. It turned out the Reset and BOOT buttons were wired between 3.3 V and ground instead of to their signal pins. Pressing either one just shorted the power rail, and the pin that puts the ESP32 into flashing mode had no way to be pulled low. The two flashes that worked were luck.

The workaround was holding a jumper wire from the ESP32's IO0 pad to a ground pad while switching the power off and on, then watching the serial output for `boot:0x3` to confirm it worked. Finding the right pad took a lot of attempts too, because this module's pins are numbered differently from most diagrams online (full write-up in `pcb/v1/PCB_V1_NOTES.md`). PCB v2 fixed the buttons, and we designed the case around it.

**Since then.** We changed how you enter volume mode (it used to take three passes, and now it's a pass and a hold), added scroll mode for Reels and Shorts, and started PCB v3 in Altium.

## What's next

- Real battery reporting. The firmware already converts the battery voltage to a percentage, but the battery pin on the PCBs is still a placeholder, so the number your phone shows isn't real yet.
- Finish PCB v3.
- A pairing gesture, so switching devices doesn't mean going into Bluetooth settings.

## License

MIT
