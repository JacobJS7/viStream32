#pragma once
// Wykrywanie wyjęcia karty SD w trakcie pracy i ponowne montowanie po jej włożeniu.
// Moduły zgłaszają podejrzenie przez sdReportError(); sdMonitorPoll() (z loop()) sprawdza
// kartę surowym odczytem sektora. Gdy nie odpowiada: sdMissing = true (ekran No SD)
// i ponawianie SD.begin() co SD_RETRY_INTERVAL_MS.
#include <Arduino.h>

// Zgłasza podejrzenie problemu z kartą (np. żaden plik playlisty się nie otworzył).
// Bezpieczne z dowolnego taska; samo sprawdzenie odbywa się w sdMonitorPoll().
void sdReportError();
void sdMonitorPoll(uint32_t now);
