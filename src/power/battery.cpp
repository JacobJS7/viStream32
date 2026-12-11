#include "power/battery.h"
#include "config.h"
#include "state.h"

static uint32_t lastBatterySampleMillis = 0;
static bool hasReading = false;

// Napięcie ogniwa Li-ion → % (krzywa rozładowania przy lekkim obciążeniu).
// Ogniwo długo trzyma ok. 3,7–3,9 V, więc liniowe przeliczenie zawyżało/zaniżało wynik.
struct VoltagePoint {
	float volts;
	uint8_t percent;
};
static const VoltagePoint kDischargeCurve[] = {
	{3.30f, 0}, {3.45f, 5}, {3.55f, 10}, {3.65f, 20}, {3.70f, 30}, {3.75f, 40},
	{3.80f, 50}, {3.86f, 60}, {3.92f, 70}, {4.00f, 80}, {4.10f, 90}, {4.20f, 100},
};

static uint8_t percentForVoltage(float volts) {
	const size_t count = sizeof(kDischargeCurve) / sizeof(kDischargeCurve[0]);
	if (volts <= kDischargeCurve[0].volts) return 0;
	if (volts >= kDischargeCurve[count - 1].volts) return 100;
	for (size_t index = 1; index < count; ++index) {
		const VoltagePoint &high = kDischargeCurve[index];
		if (volts > high.volts) continue;
		const VoltagePoint &low = kDischargeCurve[index - 1];
		float fraction = (volts - low.volts) / (high.volts - low.volts);
		return static_cast<uint8_t>(low.percent + fraction * (high.percent - low.percent) + 0.5f);
	}
	return 100;
}

void batteryBegin() {
	analogReadResolution(12);
	analogSetAttenuation(ADC_11db);
}

void updateBatteryVoltage() {
	// analogReadMilliVolts() korzysta z kalibracji ADC zapisanej w eFuse — surowe
	// raw/4095*3.3 myliło się o 0,1–0,2 V i było nieliniowe na końcach zakresu.
	uint32_t milliVoltsTotal = 0;
	for (uint8_t sample = 0; sample < BATTERY_ADC_SAMPLES; ++sample) {
		milliVoltsTotal += analogReadMilliVolts(BATTERY_ADC_PIN);
	}
	float measured = (static_cast<float>(milliVoltsTotal) / BATTERY_ADC_SAMPLES / 1000.0f) *
		VOLTAGE_DIVIDER_RATIO * BATTERY_VOLTAGE_CALIBRATION;

	// Wygładzanie: obciążenie (głośnik, Wi-Fi) chwilowo obniża napięcie.
	batteryVoltage = hasReading ? batteryVoltage + BATTERY_SMOOTHING * (measured - batteryVoltage) : measured;
	hasReading = true;
	batteryPercent = percentForVoltage(batteryVoltage);

	// Histereza: ostrzeżenie włącza się poniżej progu, gaśnie dopiero wyraźnie powyżej,
	// żeby ikona nie migała na przemian przy napięciu tuż przy progu.
	if (batteryVoltage < BATTERY_WARNING_VOLTAGE) {
		batteryLow = true;
	} else if (batteryVoltage > BATTERY_WARNING_VOLTAGE + BATTERY_WARNING_HYSTERESIS) {
		batteryLow = false;
	}

	Serial.printf("Bateria: %.3f V (pomiar %.3f V), %u%%%s\n", batteryVoltage, measured,
			batteryPercent, batteryLow ? ", NISKA" : "");
}

void batteryPoll(uint32_t now) {
	if (now - lastBatterySampleMillis >= BATTERY_SAMPLE_INTERVAL_MS) {
		lastBatterySampleMillis = now;
		updateBatteryVoltage();
	}
}
