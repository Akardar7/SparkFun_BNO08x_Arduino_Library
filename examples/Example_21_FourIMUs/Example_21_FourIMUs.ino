/*
  Four BNO08x (BNO085 / BNO086) on one ESP32, two on each I2C bus.

      IMU  bus  address                      SDA      SCL
       1    A   0x4B                         GPIO 6   GPIO 5
       2    A   0x4A                         GPIO 6   GPIO 5
       3    B   0x4B                         GPIO 2   GPIO 1
       4    B   0x4A                         GPIO 2   GPIO 1

  Every sensor also needs power and GND. Here the 3V3 pins of IMU 1 and 2 are on GPIO 4, those of IMU 3 and 4
  on GPIO 3, so the board can switch a stuck sensor off and on. With them on the board's 3V3 pin instead,
  set POWER_A and POWER_B to -1. The pins are the ones used on the LAFVIN ESP32-S3 1.83" board:
  change them below for another board.
  - The two sensors on one bus must have different addresses (ADR / DI jumper).
  - Leave the I2C pull-ups on only one of the two boards on each bus, and keep the wires short.

  Serial Monitor at 115200, one line per reading:  imu,ms,qw,qx,qy,qz
  Heading (yaw) has no compass: each sensor starts at its own heading and drifts slowly.

  Each bus has its own task, so trouble on one bus doesn't hold up the sensors on the other.
  A sensor that is missing or gets unplugged is looked for again every few seconds. Starting it can
  take a few seconds, and the other sensor on the same bus pauses meanwhile.
*/
#include <Wire.h>
#include <driver/gpio.h>
#include "SparkFun_BNO08x_Arduino_Library.h"

const int SDA_A = 6, SCL_A = 5;
const int SDA_B = 2, SCL_B = 1;
const int POWER_A = 4, POWER_B = 3;    // -1 = the sensors are on the board's 3V3 pin

const uint32_t REPORT_US = 10000;      // 10000 us = 100 readings per second from each sensor
const uint32_t START_HZ  = 100000;     // slower and safer while a sensor starts
const uint32_t RUN_HZ    = 400000;     // lower it if the wires are long
const uint32_t STALL_MS  = 1000;       // no data for this long = not running
const uint32_t RETRY_MS  = 5000;

struct Imu {
  TwoWire &wire;
  uint8_t  address;
  BNO08x   sensor;
  bool     running;
  uint32_t lastData, lastTry;
  int      fails;                      // failed starts in a row
};

Imu imus[4] = {
  { Wire,  0x4B },
  { Wire,  0x4A },
  { Wire1, 0x4B },
  { Wire1, 0x4A },
};

QueueHandle_t lines;                   // text on its way from the bus tasks to loop(), which prints it

void say(const char *format, ...) {
  char line[80];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  xQueueSend(lines, line, 0);          // queue full: drop the line, don't hold up the sensors
}

bool enableReports(Imu &m) {
  return m.sensor.enableReport(SH2_GAME_ROTATION_VECTOR, REPORT_US);
}

void startImu(int i) {
  Imu &m = imus[i];
  // Start the ESP32's I2C driver again first. A read that timed out (sensor stuck or unplugged) can stay
  // half open in it, and looking for a sensor then crashes the board (seen with ESP32 core 3.3.12).
  m.wire.end();
  m.wire.begin(i < 2 ? SDA_A : SDA_B, i < 2 ? SCL_A : SCL_B);
  m.wire.setClock(START_HZ);
  m.running = m.sensor.begin(m.address, m.wire) && enableReports(m);
  m.wire.setClock(RUN_HZ);
  m.sensor.wasReset();                 // forget the restart that starting it causes
  m.lastData = m.lastTry = millis();
  m.fails = m.running ? 0 : m.fails + 1;
  say("# IMU %d: %s\n", i + 1, m.running ? "running" : "not found");
}

// Switches one bus's two sensors off and on, which clears one that is stuck, and starts them.
// SDA and SCL are held low meanwhile, or the sensors stay half powered through them.
void restartBus(int bus) {
  const int sda = bus ? SDA_B : SDA_A, scl = bus ? SCL_B : SCL_A, power = bus ? POWER_B : POWER_A;
  if (power >= 0) {
    imus[bus * 2].wire.end();
    for (int pin : { sda, scl }) { pinMode(pin, OUTPUT_OPEN_DRAIN); digitalWrite(pin, LOW); }
    pinMode(power, OUTPUT);
    digitalWrite(power, LOW);
    delay(500);
    gpio_set_drive_capability((gpio_num_t)power, GPIO_DRIVE_CAP_3);   // strongest drive: two sensors use about 30 mA
    digitalWrite(power, HIGH);
    for (int pin : { sda, scl }) pinMode(pin, INPUT_PULLUP);
    delay(800);                        // a BNO086 needs about this long to boot
    say("# bus %c: sensor power switched off and on\n", 'A' + bus);
  }
  startImu(bus * 2);
  startImu(bus * 2 + 1);
}

// One task per bus: reads that bus's two sensors. Only this task touches them.
void busTask(void *bus) {
  int first = (int)(intptr_t)bus * 2;  // bus A: IMU 1 and 2, bus B: IMU 3 and 4
  restartBus(first / 2);

  for (;;) {
    for (int i = first; i < first + 2; i++) {
      Imu &m = imus[i];

      if (!m.running) {
        if (millis() - m.lastTry < RETRY_MS) continue;
        // Restart the power if the other sensor is down too. If it still works, do that only once, at the
        // third failed start: it interrupts the working one, and this one may just be unplugged.
        bool otherRuns = imus[first + (i == first)].running;
        if (!otherRuns || m.fails == 3) restartBus(first / 2);
        else startImu(i);
        continue;
      }

      if (m.sensor.wasReset()) enableReports(m);   // it restarted by itself: ask for data again

      if (m.sensor.getSensorEvent() && m.sensor.getSensorEventID() == SH2_GAME_ROTATION_VECTOR) {
        const auto &q = m.sensor.sensorValue.un.gameRotationVector;
        m.lastData = millis();
        float size = q.real * q.real + q.i * q.i + q.j * q.j + q.k * q.k;
        if (fabsf(size - 1) > 0.05f) continue;   // not a rotation: some sensors send one of these as they start
        say("%d,%lu,%.4f,%.4f,%.4f,%.4f\n", i + 1, (unsigned long)m.lastData, q.real, q.i, q.j, q.k);
      }

      if (millis() - m.lastData > STALL_MS) {
        m.running = false;
        say("# IMU %d: stopped\n", i + 1);
      }
    }
    vTaskDelay(1);
  }
}

void setup() {
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
  Serial.setTxBufferSize(4096);
  Serial.setTxTimeoutMs(0);            // Serial Monitor closed: drop the text, don't hold up the sensors
#endif
  Serial.begin(115200);
  delay(1000);
  lines = xQueueCreate(64, 80);
  xTaskCreatePinnedToCore(busTask, "busA", 6144, (void *)0, 2, nullptr, 1);
  xTaskCreatePinnedToCore(busTask, "busB", 6144, (void *)1, 2, nullptr, 0);
}

void loop() {
  char line[80];
  if (xQueueReceive(lines, line, portMAX_DELAY) != pdTRUE) return;
  // Whole lines only: skip one if the Serial Monitor is closed or too slow.
  if (Serial.availableForWrite() >= (int)strlen(line)) Serial.print(line);
}
