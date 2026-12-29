// SPDX-License-Identifier: BSD-2-Clause-Patent
// Empty stand-in for IcelandSuperVooc.cpp while SuperVOOC origin/safety review is open.
// Exports the exact C ABI expected by hakios_iceland_svooc.c, 0008-bluetooth-battery.patch,
// and 0012-iokit-core-power.patch. Starts nothing and touches no hardware.
#include <stddef.h>
#include <stdint.h>

extern "C" {

struct IcelandSuperVoocTelemetry;

void iceland_supervooc_probe(void) {
}

void iceland_supervooc_quiesce(void) {
}

void iceland_supervooc_sleep(bool entering) {
	(void)entering;
}

bool iceland_supervooc_is_active(void) {
	return false;
}

bool iceland_supervooc_want_standby_charge(void) {
	return false;
}

int iceland_supervooc_get_telemetry(struct IcelandSuperVoocTelemetry *out) {
	(void)out;
	return -1;
}

int iceland_supervooc_format_status(char *buf, size_t size) {
	(void)buf;
	(void)size;
	return 0;
}

} // extern "C"
