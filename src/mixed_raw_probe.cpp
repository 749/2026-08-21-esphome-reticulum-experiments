#include <Arduino.h>
#include "mixed_fallback_espnow.h"

#if defined(ESP32)
static const uint8_t PEER[6] = {0x3c,0x61,0x05,0xcf,0xd1,0x54};
static constexpr uint32_t START_MS = 2000;
static const char *PLATFORM_NAME = "ESP32";
#else
static const uint8_t PEER[6] = {0xa4,0xcf,0x12,0x24,0x94,0x00};
static constexpr uint32_t START_MS = 15000;
static const char *PLATFORM_NAME = "ESP8266";
#endif

static MixedFallbackEspNow radio(PEER, 1);
static const uint16_t SIZES[] = {1, 50, 248, 249, 300, 500};
static uint8_t payload[500];
static size_t next_test = 0;
static uint32_t next_send_ms = START_MS;
static bool reported = false;

void setup() {
  Serial.begin(115200); delay(200);
  Serial.printf("MIXED_RAW,platform,%s\n", PLATFORM_NAME);
  Serial.println("MIXED_RAW,framing,FALLBACK_HEADER");
  Serial.printf("METRIC,cpu_freq_mhz,%u\n", ESP.getCpuFreqMHz());
  Serial.printf("METRIC,factory_mac,%s\n", WiFi.macAddress().c_str());
  Serial.printf("METRIC,radio_ready,%u\n", radio.start());
  Serial.printf("METRIC,free_heap_setup,%u\n", ESP.getFreeHeap());
}

void loop() {
  radio.poll();
  if (next_test < sizeof(SIZES) / sizeof(SIZES[0]) && millis() >= next_send_ms && !radio.busy()) {
    const uint16_t length = SIZES[next_test++];
    for (uint16_t i = 0; i < length; ++i) payload[i] = uint8_t(i * 29U + length);
    Serial.printf("MIXED_RAW,send,%u,%u\n", length, radio.send(payload, length));
    next_send_ms = millis() + 500;
  }
  if (!reported && millis() > 30000 && next_test == sizeof(SIZES) / sizeof(SIZES[0]) && !radio.busy()) {
    reported = true;
    Serial.printf("MIXED_RAW,summary,%lu,%lu,%lu,%lu,%lu,%lu\n",
                  (unsigned long) radio.sent_packets(), (unsigned long) radio.rx_packets(),
                  (unsigned long) radio.send_failures(), (unsigned long) radio.callback_failures(),
                  (unsigned long) radio.queue_drops(),
                  (unsigned long) (radio.reassembly_errors() + radio.bad_payloads()));
    Serial.printf("METRIC,free_heap_final,%u\n", ESP.getFreeHeap());
#if defined(ESP8266)
    Serial.printf("METRIC,largest_block,%u\n", ESP.getMaxFreeBlockSize());
    Serial.printf("METRIC,fragmentation,%u\n", ESP.getHeapFragmentation());
#endif
  }
  delay(1);
}

