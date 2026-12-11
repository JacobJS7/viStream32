#include "audio/player.h"
#include <ESP32I2SAudio.h>
#include <BackgroundAudio.h>
#include <SD.h>
#include <vector>
#include "config.h"
#include "state.h"
#include "storage/sd_fs.h"
#include "storage/persistence.h"
#include "storage/sd_monitor.h"
#include "ui/display.h"
#include "audio/mp3_info.h"

static ESP32I2SAudio audio(I2S_BCLK, I2S_LRC, I2S_DOUT);
static BackgroundAudioMP3 mp3(audio);
static File f;                     // aktualnie odtwarzany plik (sdMutex)
static Mp3Info trackInfo;          // metadane bieżącego utworu (audioMutex + sdMutex)
static uint8_t filebuff[512];
static size_t shuffleCursor = 0;
static uint32_t trackPositionBaseSec = 0;
static uint32_t playbackReferenceMillis = 0;
static uint8_t readErrorStreak = 0;  // kolejne nieudane odczyty SD (tylko audioFeedTask)

bool playerBegin() {
	audio.setPins(I2S_BCLK, I2S_LRC, I2S_DOUT);
	mp3.setGain(currentGain);
	return mp3.begin();
}

void updatePlaybackPosition() {
	if (playbackPaused || playbackStopped) return;
	uint32_t elapsed = (millis() - playbackReferenceMillis) / 1000;
	xSemaphoreTake(stateMutex, portMAX_DELAY);
	currentPositionSec = trackPositionBaseSec + elapsed;
	xSemaphoreGive(stateMutex);
}

void resetPlaybackPosition(uint32_t positionSec) {
	trackPositionBaseSec = positionSec;
	playbackReferenceMillis = millis();
	currentPositionSec = positionSec;
}

void rebuildShuffleOrder(size_t firstTrack) {
	shuffleOrder.clear();
	for (size_t index = 0; index < tracks.size(); ++index) shuffleOrder.push_back(index);
	for (size_t index = shuffleOrder.size(); index > 1; --index) {
		size_t other = random(index);
		size_t swapIndex = index - 1;
		size_t value = shuffleOrder[swapIndex];
		shuffleOrder[swapIndex] = shuffleOrder[other];
		shuffleOrder[other] = value;
	}
	if (!shuffleOrder.empty()) {
		for (size_t index = 0; index < shuffleOrder.size(); ++index) {
			if (shuffleOrder[index] == firstTrack) {
				size_t value = shuffleOrder[0];
				shuffleOrder[0] = shuffleOrder[index];
				shuffleOrder[index] = value;
				break;
			}
		}
		shuffleCursor = 0;
	}
}

void cyclePlaybackMode() {
	xSemaphoreTake(stateMutex, portMAX_DELAY);
	if (repeatMode == REPEAT_OFF && !shuffleEnabled) {
		shuffleEnabled = true;
		repeatMode = REPEAT_OFF;
		rebuildShuffleOrder(currentTrack);
		Serial.println("Tryb: SHUFFLE");
		showToast("SHUFFLE", TOAST_ICON_SHUFFLE);
	} else if (shuffleEnabled) {
		shuffleEnabled = false;
		repeatMode = REPEAT_ONE;
		Serial.println("Tryb: REPEAT ONE");
		showToast("REPEAT ONE", TOAST_ICON_REPEAT);
	} else if (repeatMode == REPEAT_ONE) {
		repeatMode = REPEAT_ALL;
		Serial.println("Tryb: REPEAT ALL");
		showToast("REPEAT ALL", TOAST_ICON_REPEAT);
	} else {
		repeatMode = REPEAT_OFF;
		Serial.println("Tryb: NORMAL");
		showToast("NORMAL", TOAST_ICON_PLAY);
	}
	xSemaphoreGive(stateMutex);
	requestStateSave();
}

// Przewija otwarty plik do sekundy `sec` (TOC Xing dla VBR, inaczej liniowo).
// Wymaga audioMutex i sdMutex. Zwraca false gdy brak pliku lub seek się nie udał.
static bool seekFileToSecond(uint32_t sec) {
	if (!f) return false;
	uint32_t offset = mp3ByteOffsetForSecond(trackInfo, sec, static_cast<uint32_t>(f.size()));
	if (!f.seek(offset)) return false;
	mp3.flush();
	return true;
}

void restorePosition(uint32_t positionSec) {
	if (positionSec >= currentTrackDurationSec) positionSec = 0;
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	xSemaphoreTake(sdMutex, portMAX_DELAY);
	seekFileToSecond(positionSec);
	xSemaphoreGive(sdMutex);
	xSemaphoreGive(audioMutex);
	resetPlaybackPosition(positionSec);
}

bool openTrack(size_t idx, bool flushDecoder) {
	if (tracks.empty()) return false;
	if (idx >= tracks.size()) idx = 0;

	xSemaphoreTake(audioMutex, portMAX_DELAY);
	xSemaphoreTake(sdMutex, portMAX_DELAY);
	if (f) f.close();
	readErrorStreak = 0;  // licznik dotyczy pliku; chroniony sdMutex jak w audioFeedTask
	Serial.print("Otwieram: ");
	Serial.println(tracks[idx]);
	f = SD.open(tracks[idx].c_str());
	bool opened = f;
	bool isMp3 = false;
	if (opened) {
		// Metadane (ID3, bitrate, Xing/VBRI); plik zostaje ustawiony na pierwszej
		// ramce audio, więc dekoder nie dostaje tagów ani okładki.
		// Brak ramki MPEG (pusty/uszkodzony plik) = plik odrzucony, żeby nie grać ciszy.
		isMp3 = readMp3Info(f, trackInfo, APPROXIMATE_MP3_BYTES_PER_SECOND);
		if (!isMp3) f.close();
	}
	if (isMp3) {
		// Ręczna zmiana: wyrzucamy bufor, żeby nowy utwór zagrał od razu. Przy naturalnym
		// końcu bufor zostaje — w nim jest końcówka poprzedniego utworu.
		if (flushDecoder) mp3.flush();
		currentTrackDurationSec = trackInfo.durationSec;
		currentTrackTitle = trackInfo.title;
		currentTrackArtist = trackInfo.artist;
		currentTrackBitrate = trackInfo.bitrateKbps;
	}
	xSemaphoreGive(sdMutex);
	xSemaphoreGive(audioMutex);

	if (!opened) {
		Serial.println("Nie można otworzyć pliku");
		return false;
	}
	if (!isMp3) {
		Serial.println("Brak ramki MP3 — plik pusty lub uszkodzony");
		return false;
	}
	Serial.printf("MP3: %u kbps %u Hz %s, czas %u s, start audio %u\n",
			trackInfo.bitrateKbps, trackInfo.sampleRate,
			trackInfo.vbr ? "VBR" : "CBR", currentTrackDurationSec, trackInfo.audioStart);
	resetPlaybackPosition();
	return true;
}

enum PlayResult : uint8_t {
	PLAY_OK,          // utwór otwarty
	PLAY_END,         // koniec listy (bez zawijania)
	PLAY_UNREADABLE,  // żaden z próbowanych plików nie dał się otworzyć
};

// Przesuwa currentTrack o jeden w kierunku `direction` (+1 / -1), wg shuffleOrder gdy
// shuffle jest włączony. wrap = false: na końcu listy zwraca false zamiast zawinąć.
// Wymaga stateMutex.
static bool stepTrackIndex(int direction, bool wrap) {
	bool shuffled = shuffleEnabled && !shuffleOrder.empty();
	size_t count = shuffled ? shuffleOrder.size() : tracks.size();
	size_t cursor = shuffled ? shuffleCursor : currentTrack;
	if (count == 0) return false;
	if (direction > 0) {
		if (cursor + 1 >= count && !wrap) return false;
		cursor = (cursor + 1) % count;
	} else {
		if (cursor == 0 && !wrap) return false;
		cursor = cursor == 0 ? count - 1 : cursor - 1;
	}
	if (shuffled) {
		shuffleCursor = cursor;
		currentTrack = shuffleOrder[cursor];
	} else {
		currentTrack = cursor;
	}
	return true;
}

// Otwiera currentTrack; gdy się nie da, idzie dalej w kierunku `direction`.
// Najwyżej tracks.size() prób, więc nie zapętli się na liście samych złych plików.
// Wymaga stateMutex.
static PlayResult openTrackSkippingBad(int direction, bool wrap, bool flushDecoder = true) {
	for (size_t attempt = 0; attempt < tracks.size(); ++attempt) {
		if (openTrack(currentTrack, flushDecoder)) return PLAY_OK;
		Serial.printf("Pomijam plik: %s\n", tracks[currentTrack].c_str());
		if (!stepTrackIndex(direction, wrap)) return PLAY_END;
	}
	return PLAY_UNREADABLE;
}

// step = true: najpierw krok o jeden utwór, potem otwarcie z pomijaniem złych plików.
// Gdy nic się nie otworzyło (np. wyjęta karta), wraca na utwór sprzed próby — wznowienie
// (NVS, Play po włożeniu karty) dotyczy wtedy utworu, który grał, a nie przypadkowego.
// Wymaga stateMutex.
static PlayResult moveAndOpen(int direction, bool wrap, bool step, bool flushDecoder = true) {
	size_t trackBefore = currentTrack;
	size_t cursorBefore = shuffleCursor;
	PlayResult result = PLAY_END;
	if (!step || stepTrackIndex(direction, wrap)) {
		result = openTrackSkippingBad(direction, wrap, flushDecoder);
	}
	if (result == PLAY_UNREADABLE) {
		currentTrack = trackBefore;
		shuffleCursor = cursorBefore;
	}
	return result;
}

// Wznawia odtwarzanie po udanym otwarciu albo zatrzymuje je (z toastem, gdy pliki
// były nieczytelne). flushDecoder = false przy naturalnym końcu utworu: zatrzymanie
// nie ucina końcówki ostatniego utworu. Wymaga stateMutex.
static void applyPlayResult(PlayResult result, bool flushDecoder = true) {
	if (result == PLAY_OK) {
		xSemaphoreTake(audioMutex, portMAX_DELAY);
		playbackStopped = false;
		playbackPaused = false;
		mp3.unpause();
		xSemaphoreGive(audioMutex);
		return;
	}
	stopAtEnd(flushDecoder);
	if (result == PLAY_UNREADABLE) {
		Serial.println("Brak czytelnych plików — zatrzymano");
		showToast("READ ERROR");
		sdReportError();  // sd_monitor sprawdzi, czy karta w ogóle odpowiada
	}
}

bool loadPlaylistFromDirectory(const String &path, size_t selectedIndex, const String &preferredName) {
	std::vector<DirectoryEntry> entries;
	if (!scanDirectory(path.c_str(), entries)) return false;

	std::vector<String> playlist;
	bool preferredFound = false;
	for (const DirectoryEntry &entry : entries) {
		if (!entry.isDirectory && !entry.isParent) {
			if (!preferredFound && preferredName.length() > 0 && entry.name == preferredName) {
				selectedIndex = playlist.size();
				preferredFound = true;
			}
			playlist.push_back(joinPath(path, entry.name));
		}
	}
	if (playlist.empty()) return false;
	if (selectedIndex >= playlist.size()) selectedIndex = 0;

	xSemaphoreTake(stateMutex, portMAX_DELAY);
	playlistDirectory = path;
	tracks = playlist;
	currentTrack = selectedIndex;
	if (shuffleEnabled) rebuildShuffleOrder(currentTrack);
	PlayResult result = moveAndOpen(1, true, false);
	if (result == PLAY_OK) {
		applyPlayResult(result);
	} else if (result == PLAY_UNREADABLE) {
		showToast("READ ERROR");
		sdReportError();
	}
	xSemaphoreGive(stateMutex);
	return result == PLAY_OK;
}

bool playFileFromPath(const String &filePath) {
	if (!filePath.startsWith("/") || filePath.endsWith("/")) return false;
	String folder = parentPath(filePath);
	String fileName = filePath.substring(filePath.lastIndexOf('/') + 1);
	std::vector<DirectoryEntry> entries;
	if (!scanDirectory(folder.c_str(), entries)) return false;

	size_t selectedIndex = 0;
	bool found = false;
	for (const DirectoryEntry &entry : entries) {
		if (!entry.isDirectory && !entry.isParent) {
			if (entry.name == fileName) found = true;
			if (!found) ++selectedIndex;
		}
	}
	if (!found) return false;
	bool opened = loadPlaylistFromDirectory(folder, selectedIndex);
	if (opened) {
		setScreen(SCREEN_NOWPLAYING);
		requestStateSave();
	}
	return opened;
}

void advanceTrack() {
	xSemaphoreTake(stateMutex, portMAX_DELAY);
	if (tracks.empty()) {
		xSemaphoreGive(stateMutex);
		return;
	}
	applyPlayResult(moveAndOpen(1, true, true));
	xSemaphoreGive(stateMutex);
	requestStateSave();
}

void stopAtEnd(bool flushDecoder) {
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	if (flushDecoder) {
		mp3.flush();
		mp3.pause();
	}
	// Bez flush dekoder dogrywa to, co ma w buforze, a potem gra ciszę. Nic go już nie
	// karmi (audioFeedTask pomija stan stopped), a Play ze stopu robi openTrack() z flush.
	playbackStopped = true;
	playbackPaused = true;
	xSemaphoreGive(audioMutex);
	requestStateSave();
}

void closeTrackFile() {
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	xSemaphoreTake(sdMutex, portMAX_DELAY);
	if (f) f.close();
	xSemaphoreGive(sdMutex);
	xSemaphoreGive(audioMutex);
}

// Koniec utworu (EOF albo utwór porzucony po błędach odczytu). Nieczytelne pliki są
// pomijane; w trybie Normal po ostatnim utworze odtwarzanie się zatrzymuje.
void handleTrackEnd() {
	xSemaphoreTake(stateMutex, portMAX_DELAY);
	PlayResult result;
	if (tracks.empty()) {
		result = PLAY_END;
	} else if (repeatMode == REPEAT_ONE && openTrack(currentTrack, false)) {
		result = PLAY_OK;
	} else {
		// REPEAT_ONE trafia tu tylko, gdy bieżący plik przestał się otwierać — idzie dalej.
		bool wrap = repeatMode != REPEAT_OFF;
		if (repeatMode == REPEAT_ALL && shuffleEnabled && !shuffleOrder.empty() &&
			shuffleCursor + 1 >= shuffleOrder.size()) {
			rebuildShuffleOrder(currentTrack);  // nowa kolejność na kolejny obieg
		}
		// Bez flush: końcówka poprzedniego utworu zostaje w buforze dekodera i jest dograna.
		result = moveAndOpen(1, wrap, true, false);
	}
	applyPlayResult(result, false);
	xSemaphoreGive(stateMutex);
	requestStateSave();
}

void retreatTrack() {
	xSemaphoreTake(stateMutex, portMAX_DELAY);
	if (tracks.empty()) {
		xSemaphoreGive(stateMutex);
		return;
	}
	applyPlayResult(moveAndOpen(-1, true, true));
	xSemaphoreGive(stateMutex);
	requestStateSave();
}

void togglePlayPause() {
	if (playbackStopped) {
		xSemaphoreTake(stateMutex, portMAX_DELAY);
		if (!tracks.empty()) applyPlayResult(moveAndOpen(1, true, false));
		xSemaphoreGive(stateMutex);
		return;
	}

	// Przy pauzie: utrwala bieżącą pozycję w currentPositionSec (potem update nic nie liczy).
	updatePlaybackPosition();
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	if (playbackPaused) {
		// Nowy punkt odniesienia od pozycji z pauzy — inaczej czas pauzy doliczyłby się
		// do pozycji. Przed zdjęciem flagi pauzy, żeby inne taski nie policzyły ze starym.
		resetPlaybackPosition(currentPositionSec);
		mp3.unpause();
		playbackPaused = false;
	} else {
		mp3.pause();
		playbackPaused = true;
	}
	xSemaphoreGive(audioMutex);
	requestStateSave();
}

void stopPlayback() {
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	xSemaphoreTake(sdMutex, portMAX_DELAY);
	if (f) {
		f.close();
	}
	xSemaphoreGive(sdMutex);
	mp3.flush();
	mp3.pause();
	playbackStopped = true;
	playbackPaused = true;
	xSemaphoreGive(audioMutex);
	resetPlaybackPosition();
	requestStateSave();
}

void seekToSecond(uint32_t sec) {
	uint32_t duration = currentTrackDurationSec;
	if (duration > 1 && sec >= duration) sec = duration - 1;
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	xSemaphoreTake(sdMutex, portMAX_DELAY);
	if (!playbackStopped && seekFileToSecond(sec)) {
		resetPlaybackPosition(sec);
		Serial.printf("Seek: %u s\n", sec);
	}
	xSemaphoreGive(sdMutex);
	xSemaphoreGive(audioMutex);
	requestStateSave();
}

void seekBySeconds(int32_t deltaSec) {
	updatePlaybackPosition();  // bierze stateMutex — przed audio/sd (kolejność blokad)
	int64_t target = static_cast<int64_t>(currentPositionSec) + deltaSec;
	seekToSecond(target < 0 ? 0 : static_cast<uint32_t>(target));
}

void volumeUp() {
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	currentGain = min(currentGain + GAIN_STEP, MAX_GAIN);
	mp3.setGain(currentGain);
	xSemaphoreGive(audioMutex);
	Serial.print("currentGain: ");
	Serial.println(currentGain, 3);
	requestStateSave();
	showVolumeOverlay();
}

void volumeDown() {
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	currentGain = max(currentGain - GAIN_STEP, 0.0f);
	mp3.setGain(currentGain);
	xSemaphoreGive(audioMutex);
	Serial.print("currentGain: ");
	Serial.println(currentGain, 3);
	requestStateSave();
	showVolumeOverlay();
}

bool playlistEmpty() {
	xSemaphoreTake(stateMutex, portMAX_DELAY);
	bool empty = tracks.empty();
	xSemaphoreGive(stateMutex);
	return empty;
}

void setVolumePercent(int percent) {
	int value = constrain(percent, 0, 100);
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	currentGain = MAX_GAIN * value / 100.0f;
	mp3.setGain(currentGain);
	xSemaphoreGive(audioMutex);
	Serial.print("currentGain: ");
	Serial.println(currentGain, 3);
	requestStateSave();
	showVolumeOverlay();
}

void audioFeedTask(void *parameter) {
	(void)parameter;
	for (;;) {
		bool fedData = false;
		bool reachedEnd = false;
		updatePlaybackPosition();

		xSemaphoreTake(audioMutex, portMAX_DELAY);
		xSemaphoreTake(sdMutex, portMAX_DELAY);
		while (f && !playbackPaused && !playbackStopped && mp3.availableForWrite() > 512) {
			int len = f.read(filebuff, sizeof(filebuff));
			if (len > 0) {
				mp3.write(filebuff, len);
				fedData = true;
			}
			if (len == (int)sizeof(filebuff)) {
				readErrorStreak = 0;
				continue;
			}
			if (f.position() >= f.size()) {
				f.close();
				readErrorStreak = 0;
				reachedEnd = true;
				Serial.println("Koniec utworu: zamknięto plik SD");
				break;
			}
			// Krótszy odczyt przed końcem pliku = błąd karty. Ponawiamy w kolejnym obiegu
			// (po ~10 ms); gdy odczyt nie posuwa się dalej kilka razy z rzędu — porzucamy utwór.
			readErrorStreak = len > 0 ? 0 : readErrorStreak + 1;
			Serial.printf("Błąd odczytu SD: %d B w %u/%u (próba %u/%u)\n", len,
					static_cast<unsigned>(f.position()), static_cast<unsigned>(f.size()),
					readErrorStreak, TRACK_READ_RETRIES);
			if (readErrorStreak >= TRACK_READ_RETRIES) {
				f.close();
				readErrorStreak = 0;
				reachedEnd = true;
				Serial.println("Porzucam utwór po błędach odczytu");
			}
			break;
		}
		xSemaphoreGive(sdMutex);
		xSemaphoreGive(audioMutex);

		if (!fedData) vTaskDelay(pdMS_TO_TICKS(10));

		if (reachedEnd) {
			requestStateSave();
				handleTrackEnd();
		}
	}
}
