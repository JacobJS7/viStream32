// viStream32 — punkt wejścia: kolejność inicjalizacji i uruchomienie tasków.
// Mapa modułów: zobacz CLAUDE.md (sekcja Architecture).
#include <Arduino.h>
#include <SD.h>
#include "config.h"
#include "state.h"
#include "audio/player.h"
#include "input/buttons.h"
#include "net/wifi_ap.h"
#include "power/battery.h"
#include "storage/persistence.h"
#include "storage/sd_monitor.h"
#include "ui/browser.h"
#include "ui/display.h"

static TaskHandle_t audioTaskHandle = nullptr;
static TaskHandle_t uiTaskHandle = nullptr;
static TaskHandle_t wifiTaskHandle = nullptr;

#if DIAG_LOG_ENABLED
// Zapas stosu (najmniejszy od startu taska; w ESP-IDF w bajtach) i stan sterty.
// Gdy któryś zapas spadnie poniżej DIAG_STACK_WARN_BYTES — zwiększyć stos w xTaskCreatePinnedToCore.
static void logDiagnostics(uint32_t now) {
	static uint32_t lastLogMillis = 0;
	if (now - lastLogMillis < DIAG_LOG_INTERVAL_MS) return;
	lastLogMillis = now;

	struct {
		const char *name;
		TaskHandle_t handle;
	} tasks[] = {
		{"audio", audioTaskHandle},
		{"ui", uiTaskHandle},
		{"wifi", wifiTaskHandle},
		{"loop", nullptr},  // nullptr = bieżący task (Arduino loop)
	};
	String line = "[diag] stos wolny:";
	bool low = false;
	for (const auto &task : tasks) {
		if (task.handle == nullptr && strcmp(task.name, "loop") != 0) continue;
		UBaseType_t freeBytes = uxTaskGetStackHighWaterMark(task.handle);
		line += String(" ") + task.name + "=" + String(static_cast<unsigned>(freeBytes));
		if (freeBytes < DIAG_STACK_WARN_BYTES) low = true;
	}
	Serial.printf("%s | sterta: wolne=%u min=%u maxBlok=%u%s\n", line.c_str(), ESP.getFreeHeap(),
			ESP.getMinFreeHeap(), ESP.getMaxAllocHeap(), low ? " | UWAGA: mały zapas stosu!" : "");
}
#endif

static void fail() {
	while (true) {
		delay(1000);
		ESP.restart();
	}
}

void setup() {
	Serial.begin(115200);
	Serial.println("MP3 player - BackgroundAudioMP3 example");
	persistenceBegin();

	displayBegin();
	setSplashStep("SD card...");
	splashProgress = 10;
	xTaskCreatePinnedToCore(
			uiTask,
			"oled-ui",
			4096,
			nullptr,
			1,
			&uiTaskHandle,
			0);

	// Brak karty: komunikat na OLED i ponawianie zamiast restartu w pętli.
	while (!SD.begin(SD_CS)) {
		Serial.println("Błąd karty SD! Ponawiam za 2 s");
		sdMissing = true;
		SD.end();
		delay(2000);
	}
	sdMissing = false;
	Serial.println("Karta SD OK");
	batteryBegin();
	updateBatteryVoltage();
	setSplashStep("Audio...");
	splashProgress = 40;

	if (!playerBegin()) {
		Serial.println("Nie udało się uruchomić MP3 playera");
		fail();
	}
	setSplashStep("Playlist...");
	splashProgress = 70;

	audioMutex = xSemaphoreCreateMutex();
	stateMutex = xSemaphoreCreateMutex();
	sdMutex = xSemaphoreCreateMutex();
	if (audioMutex == nullptr || stateMutex == nullptr || sdMutex == nullptr) fail();

	currentDirectory = "/";
	String savedFolder;
	String savedTrackName;
	uint16_t savedTrack;
	uint32_t savedPosition;
	loadResumeState(savedFolder, savedTrackName, savedTrack, savedPosition);
	bool restored = false;
	if (savedFolder.length() > 0) {
		// Utwór szukany po nazwie pliku; indeks tylko gdy nazwy brak (starszy zapis).
		restored = loadPlaylistFromDirectory(savedFolder, savedTrack, savedTrackName);
		// Pozycję przywracamy tylko w zapisanym utworze. Gdy pliku już nie ma albo był
		// nieczytelny i został pominięty, gra inny utwór — od początku.
		bool sameTrack = false;
		xSemaphoreTake(stateMutex, portMAX_DELAY);
		if (restored && currentTrack < tracks.size()) {
			if (savedTrackName.length() > 0) {
				const String &path = tracks[currentTrack];
				sameTrack = path.substring(path.lastIndexOf('/') + 1) == savedTrackName;
			} else {
				sameTrack = currentTrack == savedTrack;
			}
		}
		xSemaphoreGive(stateMutex);
		if (sameTrack) restorePosition(savedPosition);
	}
	if (restored) {
		setScreen(SCREEN_NOWPLAYING);
	} else if (loadPlaylistFromDirectory("/muzyka", 0)) {
		setScreen(SCREEN_NOWPLAYING);
	} else {
		currentDirectory = "/";
		refreshBrowser();
		setScreen(SCREEN_BROWSER);
	}
	setSplashStep("Ready");
	splashProgress = 100;
	uiReady = true;

	// Piny muszą mieć pull-upy zanim wifiTask odczyta przełącznik Wi-Fi.
	buttonsInitPins();

	xTaskCreatePinnedToCore(
			audioFeedTask,
			"audio-feed",
			4096,
			nullptr,
			1,
			&audioTaskHandle,
			1);

	xTaskCreatePinnedToCore(
			wifiTask,
			"wifi-http",
			6144,
			nullptr,
			1,
			&wifiTaskHandle,
			0);
}

void loop() {
	yield();
	unsigned long now = millis();
	batteryPoll(now);
	buttonsPoll(now);

	if (currentScreen == SCREEN_NOWPLAYING) {
		updatePlaybackPosition();
	}
	persistencePoll(now);
	sdMonitorPoll(now);
#if DIAG_LOG_ENABLED
	logDiagnostics(now);
#endif

	delay(10);
}
