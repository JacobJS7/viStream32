#include "input/buttons.h"
#include "config.h"
#include "state.h"
#include "audio/player.h"
#include "ui/browser.h"
#include "ui/display.h"

// Przyciski są odpytywane z loop() (co ~10 ms) i odszumiane programowo: stan zmienia się
// dopiero, gdy odczyt jest stabilny przez BUTTON_DEBOUNCE_MS. Dzięki temu drgania styków
// nie generują fałszywych naciśnięć ani nie przesuwają czasu początku wciśnięcia.

struct Button {
	uint8_t pin;
	bool rawPressed;        // ostatni surowy odczyt
	bool pressed;           // stan po debounce
	uint32_t rawChangedAt;  // kiedy surowy odczyt ostatnio się zmienił
	uint32_t pressedAt;     // początek stabilnego wciśnięcia
	bool longFired;         // akcja długiego naciśnięcia już wykonana
	uint32_t lastRepeatAt;  // ostatnie powtórzenie akcji przy trzymaniu
	bool consumed;          // wciśnięcie zużyte (np. jako część kombinacji)
};

enum ButtonEdge : uint8_t { EDGE_NONE, EDGE_PRESS, EDGE_RELEASE };

static Button nextButton = {NEXT_BUTTON_PIN};
static Button prevButton = {PREV_BUTTON_PIN};
static Button playButton = {PLAY_BUTTON_PIN};
static Button browserButton = {BROWSER_BUTTON_PIN};

static bool playModifierUsed = false;  // PLAY był trzymany jako modyfikator głośności
static bool playClickPending = false;
static uint32_t lastPlayReleaseMillis = 0;

static ButtonEdge updateButton(Button &button, uint32_t now) {
	bool raw = digitalRead(button.pin) == LOW;
	if (raw != button.rawPressed) {
		button.rawPressed = raw;
		button.rawChangedAt = now;
	}
	if (raw == button.pressed || now - button.rawChangedAt < BUTTON_DEBOUNCE_MS) return EDGE_NONE;
	button.pressed = raw;
	if (raw) {
		button.pressedAt = button.rawChangedAt;
		button.longFired = false;
		button.consumed = false;
		return EDGE_PRESS;
	}
	return EDGE_RELEASE;
}

void buttonsInitPins() {
	pinMode(NEXT_BUTTON_PIN, INPUT_PULLUP);
	pinMode(PREV_BUTTON_PIN, INPUT_PULLUP);
	pinMode(PLAY_BUTTON_PIN, INPUT_PULLUP);
	pinMode(WIFI_SWITCH_PIN, INPUT_PULLUP);
	pinMode(BROWSER_BUTTON_PIN, INPUT_PULLUP);
}

static void changeVolume(int direction) {
	if (direction > 0) volumeUp();
	else volumeDown();
	playModifierUsed = true;
}

// Wspólna logika NEXT (direction = 1) i PREV (direction = -1).
static void handleSkipButton(Button &button, ButtonEdge edge, int direction, uint32_t now) {
	if (edge == EDGE_PRESS) {
		// PLAY trzymany → głośność od razu przy wciśnięciu.
		if (playButton.pressed) {
			changeVolume(direction);
			button.consumed = true;
		}
		return;
	}

	if (edge == EDGE_NONE) {
		// Długie przytrzymanie: przewinięcie od razu po LONG_PRESS_MS, bez czekania na puszczenie,
		// a przy dalszym trzymaniu kolejne SEEK_STEP_SECONDS co SEEK_REPEAT_MS.
		if (!button.pressed || button.consumed || playButton.pressed || currentScreen != SCREEN_NOWPLAYING) return;
		if (!button.longFired) {
			if (now - button.pressedAt < LONG_PRESS_MS) return;
			button.longFired = true;
		} else if (now - button.lastRepeatAt < SEEK_REPEAT_MS) {
			return;
		}
		button.lastRepeatAt = now;
		seekBySeconds(direction * SEEK_STEP_SECONDS);
		return;
	}

	// EDGE_RELEASE
	if (button.consumed || button.longFired) return;
	if (playButton.pressed) {
		// PLAY wciśnięty chwilę po NEXT/PREV — nadal traktujemy to jako zmianę głośności.
		changeVolume(direction);
	} else if (currentScreen == SCREEN_BROWSER) {
		moveBrowserSelection(direction);
	} else if (direction > 0) {
		Serial.println("Przycisk NEXT: pomijanie utworu");
		advanceTrack();  // openTrack() sam zamyka bieżący plik
	} else {
		Serial.println("Przycisk PREV: poprzedni utwór");
		retreatTrack();
	}
}

static void handlePlayButton(ButtonEdge edge, uint32_t now) {
	if (edge == EDGE_PRESS) {
		playModifierUsed = false;
		return;
	}
	if (edge != EDGE_RELEASE) return;
	if (playModifierUsed) {
		playModifierUsed = false;
		return;
	}

	if (now - playButton.pressedAt >= LONG_PRESS_MS) {
		Serial.println("Długie PLAY: stop");
		playClickPending = false;
		if (currentScreen == SCREEN_BROWSER) {
			setScreen(SCREEN_NOWPLAYING);
		} else {
			stopPlayback();
		}
	} else if (playClickPending && now - lastPlayReleaseMillis <= PLAY_DOUBLE_CLICK_MS) {
		Serial.println("Podwójny PLAY: zmiana trybu");
		playClickPending = false;
		cyclePlaybackMode();
	} else {
		playClickPending = true;
		lastPlayReleaseMillis = now;
	}
}

void buttonsPoll(unsigned long nowMs) {
	uint32_t now = static_cast<uint32_t>(nowMs);

	// Brak karty SD (ekran No SD): stan przycisków dalej śledzony, ale bez akcji.
	// Wciśnięcia trwające w tej chwili są „zużyte”, żeby puszczenie po powrocie karty nic nie zrobiło.
	if (sdMissing) {
		Button *all[] = {&playButton, &nextButton, &prevButton, &browserButton};
		for (Button *button : all) {
			updateButton(*button, now);
			if (button->pressed) button->consumed = true;
		}
		if (playButton.pressed) playModifierUsed = true;
		playClickPending = false;
		return;
	}

	// PLAY najpierw, żeby NEXT/PREV widziały jego aktualny stan w tym samym cyklu.
	handlePlayButton(updateButton(playButton, now), now);
	handleSkipButton(nextButton, updateButton(nextButton, now), 1, now);
	handleSkipButton(prevButton, updateButton(prevButton, now), -1, now);

	if (updateButton(browserButton, now) == EDGE_PRESS) {
		if (currentScreen == SCREEN_BROWSER) {
			setScreen(SCREEN_NOWPLAYING);
		} else {
			enterBrowser();
		}
	}

	if (playClickPending && !playButton.pressed && now - lastPlayReleaseMillis > PLAY_DOUBLE_CLICK_MS) {
		playClickPending = false;
		if (currentScreen == SCREEN_BROWSER) {
			selectBrowserEntry();
		} else {
			togglePlayPause();
		}
	}
}
