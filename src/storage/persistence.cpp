#include "storage/persistence.h"
#include <Preferences.h>
#include "config.h"
#include "state.h"

static Preferences preferences;
static volatile bool stateSaveRequested = false;
static uint32_t lastStateSaveMillis = 0;

// Wartości, które są teraz w NVS. Zapisujemy tylko klucze różne od nich — mniej
// zapisów flash i krótszy saveStateToNvs() w loop().
struct SavedState {
	String folder;
	String trackName;
	uint16_t trackIndex = 0;
	uint32_t positionSec = 0;
	float gain = 0.0f;
	bool shuffle = false;
	uint8_t repeatMode = REPEAT_OFF;
};
static SavedState saved;

void persistenceBegin() {
	preferences.begin("vistream", false);
	configuredSsid = preferences.isKey("wifiSsid") ? preferences.getString("wifiSsid") : WIFI_AP_SSID;
	configuredPassword = preferences.isKey("wifiPassword") ? preferences.getString("wifiPassword") : WIFI_AP_PASSWORD;
	currentGain = constrain(preferences.getFloat("lastVolume", currentGain), 0.0f, MAX_GAIN);
	shuffleEnabled = preferences.getBool("shuffle", false);
	uint8_t storedRepeatMode = preferences.getUChar("repeatMode", REPEAT_OFF);
	repeatMode = storedRepeatMode <= REPEAT_ALL ? static_cast<RepeatMode>(storedRepeatMode) : REPEAT_OFF;

	// Kopia stanu z NVS (surowe wartości, bez korekt powyżej — porównujemy z tym, co w NVS).
	saved.folder = preferences.getString("lastFolder", "");
	saved.trackName = preferences.isKey("lastTrackName") ? preferences.getString("lastTrackName") : String();
	saved.trackIndex = preferences.getUShort("lastTrackIndex", 0);
	saved.positionSec = preferences.getUInt("lastPositionSec", 0);
	saved.gain = preferences.getFloat("lastVolume", -1.0f);  // brak klucza = wymusza zapis
	saved.shuffle = shuffleEnabled;
	saved.repeatMode = storedRepeatMode;
	if (!preferences.isKey("shuffle")) saved.shuffle = !shuffleEnabled;
	if (!preferences.isKey("repeatMode")) saved.repeatMode = 0xFF;
}

void loadResumeState(String &folder, String &trackName, uint16_t &trackIndex, uint32_t &positionSec) {
	folder = preferences.getString("lastFolder", "");
	trackName = preferences.isKey("lastTrackName") ? preferences.getString("lastTrackName") : String();
	trackIndex = preferences.getUShort("lastTrackIndex", 0);
	positionSec = preferences.getUInt("lastPositionSec", 0);
}

void saveWifiConfig(const String &ssid, const String &password) {
	preferences.putString("wifiSsid", ssid);
	preferences.putString("wifiPassword", password);
}

void requestStateSave() {
	stateSaveRequested = true;
}

void saveStateToNvs() {
	String folder;
	String trackName;
	uint16_t trackIndex;
	uint32_t position;
	float gain;
	bool shuffle;
	uint8_t savedRepeatMode;

	xSemaphoreTake(stateMutex, portMAX_DELAY);
	folder = playlistDirectory;
	trackIndex = static_cast<uint16_t>(currentTrack);
	if (currentTrack < tracks.size()) {
		const String &path = tracks[currentTrack];
		trackName = path.substring(path.lastIndexOf('/') + 1);
	}
	position = currentPositionSec;
	shuffle = shuffleEnabled;
	savedRepeatMode = static_cast<uint8_t>(repeatMode);
	xSemaphoreGive(stateMutex);
	xSemaphoreTake(audioMutex, portMAX_DELAY);
	gain = currentGain;
	xSemaphoreGive(audioMutex);

	// Flaga zdejmowana przed zapisem: zgłoszenie w trakcie zapisu nie przepadnie.
	stateSaveRequested = false;
	lastStateSaveMillis = millis();

	uint8_t written = 0;
	if (folder != saved.folder) {
		preferences.putString("lastFolder", folder);
		saved.folder = folder;
		++written;
	}
	if (trackName != saved.trackName) {
		preferences.putString("lastTrackName", trackName);  // główny klucz wznowienia
		saved.trackName = trackName;
		++written;
	}
	if (trackIndex != saved.trackIndex) {
		preferences.putUShort("lastTrackIndex", trackIndex);  // zapas, gdy pliku o tej nazwie już nie ma
		saved.trackIndex = trackIndex;
		++written;
	}
	if (position != saved.positionSec) {
		preferences.putUInt("lastPositionSec", position);
		saved.positionSec = position;
		++written;
	}
	if (gain != saved.gain) {
		preferences.putFloat("lastVolume", gain);
		saved.gain = gain;
		++written;
	}
	if (shuffle != saved.shuffle) {
		preferences.putBool("shuffle", shuffle);
		saved.shuffle = shuffle;
		++written;
	}
	if (savedRepeatMode != saved.repeatMode) {
		preferences.putUChar("repeatMode", savedRepeatMode);
		saved.repeatMode = savedRepeatMode;
		++written;
	}
	if (written > 0) Serial.printf("NVS: zapisano %u kluczy (pozycja %u s)\n", written, position);
}

void persistencePoll(uint32_t now) {
	// Okresowo tylko w trakcie odtwarzania (na każdym ekranie) — w pauzie i stopie pozycja
	// stoi, a jej zmianę (pauza, seek, stop) zgłasza requestStateSave().
	bool playing = !playbackPaused && !playbackStopped;
	if (stateSaveRequested || (playing && now - lastStateSaveMillis >= STATE_SAVE_INTERVAL_MS)) {
		saveStateToNvs();
	}
}
