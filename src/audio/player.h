#pragma once
// Odtwarzacz: playlista, sterowanie, głośność i task karmiący dekoder (Core 1).
// Czas, pozycja i seek z metadanych MP3 (audio/mp3_info: bitrate, Xing/VBRI, TOC);
// APPROXIMATE_MP3_BYTES_PER_SECOND tylko gdy nie da się odczytać nagłówka ramki.
#include <Arduino.h>

// Inicjalizacja I2S i dekodera MP3. false = błąd.
bool playerBegin();
void audioFeedTask(void *parameter);

// preferredName: nazwa pliku do zagrania; gdy jest w folderze, ma pierwszeństwo przed selectedIndex.
bool loadPlaylistFromDirectory(const String &path, size_t selectedIndex, const String &preferredName = String());
bool playFileFromPath(const String &filePath);
// flushDecoder = false przy naturalnym końcu utworu: końcówka poprzedniego utworu,
// która jest jeszcze w buforze dekodera, zostaje odegrana (bez ucinania).
bool openTrack(size_t idx, bool flushDecoder = true);
// Zamyka plik bieżącego utworu (bez zmiany stanu odtwarzania). Przed SD.end().
void closeTrackFile();
void advanceTrack();
void retreatTrack();
void handleTrackEnd();
// flushDecoder = false: zatrzymuje bez wyrzucania bufora (końcówka utworu się dogrywa).
void stopAtEnd(bool flushDecoder = true);
void togglePlayPause();
void stopPlayback();
bool playlistEmpty();

void seekBySeconds(int32_t deltaSec);
void seekToSecond(uint32_t sec);
void restorePosition(uint32_t positionSec);
void updatePlaybackPosition();
void resetPlaybackPosition(uint32_t positionSec = 0);

void volumeUp();
void volumeDown();
void setVolumePercent(int percent);

// Wymaga stateMutex po stronie wywołującego.
void rebuildShuffleOrder(size_t firstTrack);
void cyclePlaybackMode();
