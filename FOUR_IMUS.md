# Four BNO08x sensors on one ESP32

This branch lets up to four BNO080 / BNO085 / BNO086 sensors work at once, two on each I2C bus.
Start with the example in `examples/Example_21_FourIMUs`.

This is an unofficial change to the library, not a release by its maker.

## Install

1. On GitHub, choose the `four-imu` branch, then **Code > Download ZIP**.
2. If the normal version of this library is installed, remove it first: they have the same name.
3. In the Arduino IDE: **Sketch > Include Library > Add .ZIP Library**.

## Wiring: one pair per I2C bus

| IMU | Bus | Address | SDA | SCL | Power (3V3 pin) |
|---|---|---|---|---|---|
| 1 | A | 0x4B | GPIO 6 | GPIO 5 | GPIO 4 |
| 2 | A | 0x4A | GPIO 6 | GPIO 5 | GPIO 4 |
| 3 | B | 0x4B | GPIO 2 | GPIO 1 | GPIO 3 |
| 4 | B | 0x4A | GPIO 2 | GPIO 1 | GPIO 3 |

- GND of every sensor goes to the board's GND.
- Power comes from a GPIO so the board can switch the sensors off and on when one is stuck. If yours are on the
  board's 3V3 pin, set `POWER_A` and `POWER_B` to -1 in the example. Never connect one sensor to both, and never use 5V.
- The two sensors on one bus need different addresses (ADR jumper).
- Keep the I2C pull-ups on only one of the two boards on each bus, and keep the wires short.
- The pins are the ones used on the LAFVIN ESP32-S3 1.83" board. Change them at the top of the example for another board.

## What was changed

- Each sensor object has its own memory, pins, address and flags. Before, they were shared, so only the first sensor started.
- Includes the earlier fix: a lost reply gives up after 1 second instead of freezing the sketch.
- Sending to an unplugged sensor gives up after 0.5 seconds (`TX_TIMEOUT_US` in `src/shtp.c`).
- `begin()` can be tried again after it failed.
- `getSensorEvent()` no longer reports a new reading when there is none.
- Two tasks can be used, one per bus, as the examples do. Don't use the same sensor object from two tasks.

The limit is `SH2_MAX_INSTANCES` in `src/sh2_hal.h`: 4 on the ESP32, 1 on other boards.

## Good to know

- **In your own sketch:** call `Wire.end()` and `Wire.begin(SDA, SCL)` before trying `begin()` again on a sensor that
  stopped. After a read that timed out, the ESP32's I2C driver (core 3.3.12) can otherwise crash the board. The
  examples do this.
- The examples switch a bus's sensor power off and on at start-up, when both its sensors have stopped, and once
  when one keeps failing to start.
- `getSensorEvent()` returns one reading at a time. If you turn on several report types and two arrive
  together in one packet, only the last is returned (the original libraries do this too).
- These have the same names as the normal libraries. "Update" in the Arduino IDE would replace them.
- Tested with four real sensors on the LAFVIN board, about 100 readings per second each, in runs under a minute.
  With the sensor power cut on purpose, all four came back in about 3 seconds. Not tested for hours.
