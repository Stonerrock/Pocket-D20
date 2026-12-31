#include "imu_qmi8658.h"

#include <emscripten.h>
#include <math.h>
#include <stdint.h>

static float s_ax = 0.0f;
static float s_ay = 0.0f;
static float s_az = 1.0f;
static int s_shake_ticks = 0;

bool imu_qmi8658_init(void) {
    return true;
}

bool imu_qmi8658_ready(void) {
    return true;
}

/* Im Simulator setzen JS-Steuerung/Handy-Sensoren direkt die Beschleunigung in g */
EMSCRIPTEN_KEEPALIVE void pocket_web_set_imu(float ax, float ay, float az) {
    s_ax = ax;
    s_ay = ay;
    s_az = az;
}

EMSCRIPTEN_KEEPALIVE void pocket_web_shake(void) {
    s_shake_ticks = 28; /* ~460 ms kraeftiger Schuettel-Impuls */
}

bool imu_qmi8658_read_accel(float *x, float *y, float *z) {
    float rx = s_ax;
    float ry = s_ay;
    float rz = s_az;
    if (s_shake_ticks > 0) {
        float dir = (s_shake_ticks & 1) ? 1.0f : -1.0f;
        rx += dir * 2.15f;
        ry += dir * 1.45f;
        rz += dir * 1.20f;
        s_shake_ticks--;
    }
    if (x) *x = rx;
    if (y) *y = ry;
    if (z) *z = rz;
    return true;
}

/* Identische SO(3)-Rodrigues-3D-Nullpunkt-Kalibrierung wie auf dem ESP32-S3 */
void imu_tilt_zero_reset(ImuTiltZero *z) {
    if (!z) return;
    z->r[0] = 1.0f; z->r[1] = 0.0f; z->r[2] = 0.0f;
    z->r[3] = 0.0f; z->r[4] = 1.0f; z->r[5] = 0.0f;
    z->r[6] = 0.0f; z->r[7] = 0.0f; z->r[8] = 1.0f;
    z->valid = false;
}

bool imu_tilt_zero_capture(ImuTiltZero *z) {
    if (!z) return false;
    float ax = 0.0f, ay = 0.0f, az = 1.0f;
    if (!imu_qmi8658_read_accel(&ax, &ay, &az)) return false;
    float vx = -ay;
    float vy = -ax;
    float vz = az;
    float mag = sqrtf(vx * vx + vy * vy + vz * vz);
    if (mag < 0.25f) return false;
    float ux = vx / mag;
    float uy = vy / mag;
    float uz = vz / mag;

    if (uz <= -0.999f) {
        z->r[0] = 1.0f; z->r[1] =  0.0f; z->r[2] =  0.0f;
        z->r[3] = 0.0f; z->r[4] = -1.0f; z->r[5] =  0.0f;
        z->r[6] = 0.0f; z->r[7] =  0.0f; z->r[8] = -1.0f;
    } else {
        float inv = 1.0f / (1.0f + uz);
        z->r[0] = 1.0f - ux * ux * inv;
        z->r[1] = -ux * uy * inv;
        z->r[2] = -ux;
        z->r[3] = -ux * uy * inv;
        z->r[4] = 1.0f - uy * uy * inv;
        z->r[5] = -uy;
        z->r[6] = ux;
        z->r[7] = uy;
        z->r[8] = uz;
    }
    z->valid = true;
    return true;
}

void imu_tilt_apply(const ImuTiltZero *z, float ax, float ay, float az, float *gx, float *gy) {
    float vx = -ay;
    float vy = -ax;
    float vz = az;
    if (!z || !z->valid) {
        if (gx) *gx = vx;
        if (gy) *gy = vy;
        return;
    }
    if (gx) *gx = z->r[0] * vx + z->r[1] * vy + z->r[2] * vz;
    if (gy) *gy = z->r[3] * vx + z->r[4] * vy + z->r[5] * vz;
}

bool imu_tilt_read(const ImuTiltZero *z, float *gx, float *gy) {
    float ax = 0.0f, ay = 0.0f, az = 1.0f;
    if (!imu_qmi8658_read_accel(&ax, &ay, &az)) return false;
    imu_tilt_apply(z, ax, ay, az, gx, gy);
    return true;
}
