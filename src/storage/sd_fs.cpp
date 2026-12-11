#include "storage/sd_fs.h"
#include <SD.h>
#include <algorithm>
#include "state.h"

static char asciiLower(char c) {
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

static bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool hasMp3Extension(const String &name) {
	size_t length = name.length();
	if (length < 4) return false;
	const char *ext = name.c_str() + length - 4;
	return ext[0] == '.' && asciiLower(ext[1]) == 'm' && asciiLower(ext[2]) == 'p' && ext[3] == '3';
}

// Porównanie „naturalne” bez rozróżniania wielkości liter (ASCII): ciągi cyfr porównywane
// jako liczby, więc "2.mp3" < "10.mp3". Znaki spoza ASCII (UTF-8) — bajtowo.
int naturalCompare(const String &a, const String &b) {
	const char *pa = a.c_str();
	const char *pb = b.c_str();
	while (*pa && *pb) {
		if (isDigit(*pa) && isDigit(*pb)) {
			while (*pa == '0' && isDigit(pa[1])) ++pa;  // zera wiodące nie zmieniają wartości
			while (*pb == '0' && isDigit(pb[1])) ++pb;
			const char *ea = pa;
			const char *eb = pb;
			while (isDigit(*ea)) ++ea;
			while (isDigit(*eb)) ++eb;
			if (ea - pa != eb - pb) return (ea - pa) < (eb - pb) ? -1 : 1;  // krótsza liczba = mniejsza
			for (; pa < ea; ++pa, ++pb) {
				if (*pa != *pb) return *pa < *pb ? -1 : 1;
			}
			continue;
		}
		uint8_t ca = static_cast<uint8_t>(asciiLower(*pa));
		uint8_t cb = static_cast<uint8_t>(asciiLower(*pb));
		if (ca != cb) return ca < cb ? -1 : 1;
		++pa;
		++pb;
	}
	if (*pa || *pb) return *pa ? 1 : -1;  // krótszy napis pierwszy
	return 0;
}

// ".." pierwszy, potem katalogi, potem pliki; w grupie kolejność naturalna.
static bool entryLess(const DirectoryEntry &a, const DirectoryEntry &b) {
	if (a.isParent != b.isParent) return a.isParent;
	if (a.isDirectory != b.isDirectory) return a.isDirectory;
	int order = naturalCompare(a.name, b.name);
	if (order != 0) return order < 0;
	return strcmp(a.name.c_str(), b.name.c_str()) < 0;  // "a.mp3" vs "A.mp3": stała kolejność
}

String joinPath(const String &base, const String &name) {
	if (base == "/") return "/" + name;
	return base + "/" + name;
}

String parentPath(const String &path) {
	if (path == "/") return "/";
	int separator = path.lastIndexOf('/');
	if (separator <= 0) return "/";
	return path.substring(0, separator);
}

bool scanDirectory(const char *path, std::vector<DirectoryEntry> &scannedEntries) {
	scannedEntries.clear();
	File dir;

	xSemaphoreTake(sdMutex, portMAX_DELAY);
	dir = SD.open(path);
	if (!dir || !dir.isDirectory()) {
		xSemaphoreGive(sdMutex);
		return false;
	}

	if (String(path) != "/") {
		scannedEntries.push_back({"..", true, true, 0});
	}

	File entry = dir.openNextFile();
	while (entry) {
		String name = entry.name();
		int separator = name.lastIndexOf('/');
		if (separator >= 0) name = name.substring(separator + 1);
		if (entry.isDirectory() || hasMp3Extension(name)) {
			scannedEntries.push_back({name, entry.isDirectory(), false, entry.isDirectory() ? 0 : static_cast<uint32_t>(entry.size())});
		}
		entry.close();
		entry = dir.openNextFile();
	}
	dir.close();
	xSemaphoreGive(sdMutex);

	// Kolejność katalogu FAT to kolejność kopiowania — sortujemy (już bez sdMutex).
	std::sort(scannedEntries.begin(), scannedEntries.end(), entryLess);
	return true;
}

// Usuwa plik lub katalog wraz z zawartością. sdMutex brany per operacja,
// żeby długie kasowanie nie zagłodziło audioFeedTask.
bool removePathRecursive(const String &path, uint8_t depth) {
	if (depth > 8) return false;

	xSemaphoreTake(sdMutex, portMAX_DELAY);
	File node = SD.open(path.c_str());
	if (!node) {
		xSemaphoreGive(sdMutex);
		return false;
	}
	bool isDirectory = node.isDirectory();
	std::vector<String> children;
	if (isDirectory) {
		File child = node.openNextFile();
		while (child) {
			String name = child.name();
			int separator = name.lastIndexOf('/');
			if (separator >= 0) name = name.substring(separator + 1);
			children.push_back(name);
			child.close();
			child = node.openNextFile();
		}
	}
	node.close();
	if (!isDirectory) {
		bool removed = SD.remove(path.c_str());
		xSemaphoreGive(sdMutex);
		return removed;
	}
	xSemaphoreGive(sdMutex);

	for (const String &name : children) {
		if (!removePathRecursive(joinPath(path, name), depth + 1)) return false;
		taskYIELD();
	}

	xSemaphoreTake(sdMutex, portMAX_DELAY);
	bool removed = SD.rmdir(path.c_str());
	xSemaphoreGive(sdMutex);
	return removed;
}
