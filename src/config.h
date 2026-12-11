#pragma once
// Konfiguracja sprzętu i stałe strojenia. Jedyne miejsce na numery pinów.

// I2S DOUT uses GPIO 27; I2C remains on SDA 21 and SCL 22.
#define I2S_BCLK  26
#define I2S_LRC   25
#define I2S_DOUT  27
#define I2C_SDA   21
#define I2C_SCL   22

#define SD_CS     5
#define SD_RETRY_INTERVAL_MS 2000UL  // ponawianie SD.begin() po wyjęciu karty
#define BATTERY_ADC_PIN 34
#define BATTERY_ADC_SAMPLES 12
#define VOLTAGE_DIVIDER_RATIO 2.0f
#define BATTERY_SAMPLE_INTERVAL_MS 3000UL
#define NEXT_BUTTON_PIN 4
#define PREV_BUTTON_PIN 33
#define PLAY_BUTTON_PIN 32
#define WIFI_SWITCH_PIN 16
#define BROWSER_BUTTON_PIN 17
#define LONG_PRESS_MS 800
#define BUTTON_DEBOUNCE_MS 30UL
#define PLAY_DOUBLE_CLICK_MS 400
#define WIFI_SWITCH_POLL_MS 250UL
#define SEEK_STEP_SECONDS 10
#define SEEK_REPEAT_MS 500UL  // przy dalszym trzymaniu NEXT/PREV kolejne przewinięcie co tyle ms
#define STATE_SAVE_INTERVAL_MS 30000UL  // okresowy zapis pozycji do NVS, tylko w trakcie odtwarzania
#define TRACK_READ_RETRIES 5  // nieudane odczyty SD z rzędu (co ~10 ms), po których utwór jest porzucany
#define APPROXIMATE_MP3_BYTES_PER_SECOND 16000UL  // fallback (128 kbps), gdy nagłówek MP3 nieczytelny
#define UI_ANIMATIONS 1
#define UI_FRAME_INTERVAL_MS 40UL
#define UI_TRANSITION_MS 280UL
#define UI_TRANSITION_FRAME_MS 15UL  // odstęp klatek w trakcie przejścia (i tak ogranicza go I2C, ~26 ms/klatkę)
#define UI_VOLUME_OVERLAY_MS 1500UL
#define UI_TOAST_MS 1200UL
#define FW_VERSION "1.4"
#define BATTERY_WARNING_VOLTAGE 3.4f
#define BATTERY_WARNING_HYSTERESIS 0.1f  // ostrzeżenie gaśnie dopiero powyżej progu + tyle V
#define BATTERY_SMOOTHING 0.3f           // waga nowego pomiaru (0..1) w średniej kroczącej
// Korekta tolerancji rezystorów dzielnika: multimetr / odczyt z serialu (np. 4.10 / 4.05 = 1.012).
#define BATTERY_VOLTAGE_CALIBRATION 1.0f
#define DEFAULT_GAIN 0.005f
#define MAX_GAIN 0.05f
#define GAIN_STEP 0.0025f
#define WIFI_AP_SSID "vistream32"
#define WIFI_AP_PASSWORD "vistream1234"
// Nazwa mDNS: strona dostępna pod http://<MDNS_HOSTNAME>.local
#define MDNS_HOSTNAME "vistream32"
// Diagnostyka w logu: zapas stosu tasków i stan sterty co DIAG_LOG_INTERVAL_MS (0 = wyłączona).
#define DIAG_LOG_ENABLED 1
#define DIAG_LOG_INTERVAL_MS 30000UL
#define DIAG_STACK_WARN_BYTES 512
#define WEB_FILES_CHUNK_BYTES 1024  // /files: wielkość kawałka odpowiedzi JSON (chunked)

