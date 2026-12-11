#pragma once
// Operacje na karcie SD i ścieżkach. Każda funkcja sama bierze sdMutex.
#include <Arduino.h>
#include <vector>
#include "types.h"

String joinPath(const String &base, const String &name);
String parentPath(const String &path);
// Wypełnia `scannedEntries` katalogami i plikami .mp3 (z wpisem ".." poza "/"),
// posortowanymi: "..", katalogi, pliki; w grupie naturalnie, bez rozróżniania wielkości liter.
bool scanDirectory(const char *path, std::vector<DirectoryEntry> &scannedEntries);
// true dla rozszerzenia .mp3 w dowolnej wielkości liter.
bool hasMp3Extension(const String &name);
// <0 / 0 / >0; liczby w nazwach porównywane jako liczby ("2" < "10").
int naturalCompare(const String &a, const String &b);
// Usuwa plik lub katalog wraz z zawartością.
bool removePathRecursive(const String &path, uint8_t depth = 0);
