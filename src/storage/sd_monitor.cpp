#include "storage/sd_monitor.h"
#include <SD.h>
#include "config.h"
#include "state.h"
#include "audio/player.h"
#include "ui/browser.h"

static volatile bool errorReported = false;
static uint32_t lastRetryMillis = 0;
static uint8_t sectorBuffer[512];  // surowy odczyt sektora 0 (tylko test obecności karty)

void sdReportError() {
	errorReported = true;
}

// Czy zamontowana karta odpowiada. Odczyt surowego sektora omija bufory FATFS, więc
// naprawdę pyta kartę. Po błędzie sterownik oznacza kartę jako niezainicjowaną i każdy
// kolejny odczyt też się nie uda — dlatego po wyjęciu trzeba SD.end() + SD.begin().
static bool cardResponds() {
	xSemaphoreTake(sdMutex, portMAX_DELAY);
	bool ok = SD.readRAW(sectorBuffer, 0);
	xSemaphoreGive(sdMutex);
	return ok;
}

static bool remountCard() {
	closeTrackFile();  // SD.end() unieważnia otwarte pliki
	xSemaphoreTake(sdMutex, portMAX_DELAY);
	SD.end();
	bool ok = SD.begin(SD_CS);
	xSemaphoreGive(sdMutex);
	return ok;
}

void sdMonitorPoll(uint32_t now) {
	if (!sdMissing) {
		if (!errorReported) return;
		errorReported = false;
		if (cardResponds()) {
			Serial.println("Karta SD odpowiada — błąd dotyczył samych plików");
			return;
		}
		Serial.println("Karta SD nie odpowiada — zatrzymuję, ekran No SD");
		if (!playbackStopped) stopAtEnd();  // pozycja zostaje (wznowienie z NVS)
		closeTrackFile();
		xSemaphoreTake(sdMutex, portMAX_DELAY);
		SD.end();
		xSemaphoreGive(sdMutex);
		sdMissing = true;
		lastRetryMillis = now;
		return;
	}

	// Brak karty: ponawiamy montowanie co SD_RETRY_INTERVAL_MS.
	errorReported = false;
	if (now - lastRetryMillis < SD_RETRY_INTERVAL_MS) return;
	lastRetryMillis = now;
	if (!remountCard()) return;

	Serial.println("Karta SD wróciła — odświeżam przeglądarkę");
	// Mogła wrócić inna karta: gdy folderu przeglądarki nie ma, start od korzenia.
	xSemaphoreTake(stateMutex, portMAX_DELAY);
	String directory = currentDirectory;
	xSemaphoreGive(stateMutex);
	xSemaphoreTake(sdMutex, portMAX_DELAY);
	bool directoryExists = SD.exists(directory.c_str());
	xSemaphoreGive(sdMutex);
	if (!directoryExists) {
		xSemaphoreTake(stateMutex, portMAX_DELAY);
		currentDirectory = "/";
		browserSelection = 0;
		browserOffset = 0;
		xSemaphoreGive(stateMutex);
	}
	refreshBrowser();
	sdMissing = false;
	// Odtwarzanie zostaje zatrzymane; PLAY wznawia bieżący utwór (od początku).
}
