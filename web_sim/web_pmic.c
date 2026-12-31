#include "pmic_axp2101.h"

bool pmic_axp2101_init(void) {
    return true;
}

bool pmic_axp2101_ready(void) {
    return true;
}

bool pmic_axp2101_read(PmicBatteryInfo *out) {
    if (!out) return false;
    out->bat_present = true;
    out->vbus_good = true;
    out->charging = false;
    out->voltage_mv = 4120;
    out->percent = 92;
    return true;
}
