#pragma once

#include <stdbool.h>

/* Initialisiert den QMI8658-Beschleunigungssensor auf dem gemeinsamen BSP-I2C-Bus (0x6B).
 * Gibt true zurueck, wenn der Sensor gefunden und konfiguriert wurde. */
bool imu_qmi8658_init(void);

/* Liest die Beschleunigung in g im Board-Koordinatensystem aus:
 *   x = rechts am Display, y = unten am Display, z = aus dem Display heraus (+1g flach oben). */
bool imu_qmi8658_read_accel(float *x, float *y, float *z);

bool imu_qmi8658_ready(void);

/* 3D-Nullpunkt-Kalibrierung (Rodrigues-Rotation u0 -> (0, 0, +1))
 * fuer beliebige Haltewinkel (0, 45, 90 oder 180 Grad). */
typedef struct {
    float r[9];
    bool valid;
} ImuTiltZero;

void imu_tilt_zero_reset(ImuTiltZero *z);
bool imu_tilt_zero_capture(ImuTiltZero *z);
void imu_tilt_apply(const ImuTiltZero *z, float ax, float ay, float az, float *gx, float *gy);
bool imu_tilt_read(const ImuTiltZero *z, float *gx, float *gy);
