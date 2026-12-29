// The motion sensor HAL on the kernel's own ST drivers, with made-up chips on i2c-stub:
// the registers say what a phone standing upright and turning would. Runs as /init.
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <thread>

#include <hardware/sensors.h>

extern "C" sensors_module_t HMI;
static int bad;
#define CHECK(x) do { bool k = (x); printf("%s %s\n", k ? "ok  " : "FAIL", #x); bad += !k; } while (0)

static int64_t boot_ns() {
    timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}
static void put(const char* path, const char* text) {
    int fd = open(path, O_WRONLY);
    if (fd < 0 || write(fd, text, strlen(text)) < 0) { bad++; printf("FAIL %s <- %s: %m\n", path, text); }
    if (fd >= 0) close(fd);
}
static void reg(int fd, int chip, int at, int value) {
    i2c_smbus_data d;
    d.byte = value;
    i2c_smbus_ioctl_data a = {I2C_SMBUS_WRITE, (__u8)at, I2C_SMBUS_BYTE_DATA, &d};
    if (ioctl(fd, I2C_SLAVE_FORCE, chip) || ioctl(fd, I2C_SMBUS, &a)) { bad++; printf("FAIL i2c: %m\n"); }
}
static void axes(int fd, int chip, int at, int x, int y, int z) {
    const int v[3] = {x, y, z};
    for (int i = 0; i < 3; i++) {
        reg(fd, chip, at + 2 * i, v[i] & 0xff);
        reg(fd, chip, at + 2 * i + 1, (v[i] >> 8) & 0xff);
    }
}
static bool near(float a, float b) { return fabsf(a - b) < 0.03f; }

struct Seen {
    int count[2] = {}, wrong = 0, late = 0, flushes = 0;
    int64_t first[2] = {}, last[2] = {};
    double hz(int i) { return count[i] < 2 ? 0 : (count[i] - 1) * 1e9 / (last[i] - first[i]); }
};

static Seen watch(sensors_poll_device_1* dev, const float want[2][3], double seconds) {
    Seen s;
    const int64_t end = boot_ns() + (int64_t)(seconds * 1e9);
    while (boot_ns() < end) {
        sensors_event_t e[32];
        int n = dev->poll(&dev->v0, e, 32);
        if (n <= 0) { bad++; printf("FAIL poll: %d\n", n); break; }
        for (int i = 0; i < n; i++) {
            if (e[i].type == SENSOR_TYPE_META_DATA) { s.flushes++; continue; }
            int k = e[i].sensor;
            bool same = true;
            for (int a = 0; a < 3; a++) same &= near(e[i].data[a], want[k][a]);
            if (!same && !s.wrong++) printf("     sensor %d gave %f %f %f\n", k, e[i].data[0], e[i].data[1], e[i].data[2]);
            if (llabs(boot_ns() - e[i].timestamp) > 200000000) s.late++;
            if (!s.count[k]++) s.first[k] = e[i].timestamp;
            s.last[k] = e[i].timestamp;
        }
    }
    printf("     accelerometer %d (%.1f Hz), gyroscope %d (%.1f Hz)\n", s.count[0], s.hz(0), s.count[1], s.hz(1));
    return s;
}

int main() {
    mount("dev", "/dev", "devtmpfs", 0, nullptr);
    mkdir("/sys", 0755);
    mount("sys", "/sys", "sysfs", 0, nullptr);
    mkdir("/config", 0755);
    mount("config", "/config", "configfs", 0, nullptr);
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("SENSOR TEST starts\n");

    // As init.n41.rc does
    CHECK(mkdir("/config/iio/triggers/hrtimer/n41-accel", 0755) == 0);
    CHECK(mkdir("/config/iio/triggers/hrtimer/n41-gyro", 0755) == 0);

    char path[128], name[64] = "";
    int bus = -1;
    for (int i = 0; i < 8 && bus < 0; i++) {
        snprintf(path, sizeof(path), "/sys/bus/i2c/devices/i2c-%d/name", i);
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            ssize_t n = read(fd, name, sizeof(name) - 1);
            if (n > 0 && !strncmp(name, "SMBus stub", 10)) bus = i;
            close(fd);
        }
    }
    CHECK(bus >= 0);
    snprintf(path, sizeof(path), "/dev/i2c-%d", bus);
    int i2c = open(path, O_RDWR);
    CHECK(i2c >= 0);
    // At 4 g, 1 g is 8197 steps. At 2000 deg/s, 1 rad/s is 818.5.
    // The gyroscope's driver sets bit 7 of the register number for every read.
    reg(i2c, 0x1d, 0x0f, 0x3f);
    axes(i2c, 0x1d, 0x28, 0, -8197, 0);
    reg(i2c, 0x6a, 0x8f, 0xd5);
    axes(i2c, 0x6a, 0xa8, -819, 1637, -2456);
    snprintf(path, sizeof(path), "/sys/bus/i2c/devices/i2c-%d/new_device", bus);
    put(path, ACCEL_NAME " 0x1d");
    put(path, GYRO_NAME " 0x6a");

    const sensor_t* list;
    CHECK(HMI.get_sensors_list(&HMI, &list) == 2);
    hw_device_t* raw = nullptr;
    CHECK(HMI.common.methods->open(&HMI.common, SENSORS_HARDWARE_POLL, &raw) == 0);
    auto* dev = reinterpret_cast<sensors_poll_device_1*>(raw);
    const float want[2][3] = {{0, 9.807f, 0}, {1, 2, 3}};

    CHECK(dev->flush(dev, 0) == -EINVAL);  // not on yet
    CHECK(dev->batch(dev, 0, 0, 20000000, 0) == 0);
    CHECK(dev->activate(&dev->v0, 0, 1) == 0);
    CHECK(dev->batch(dev, 1, 0, 10000000, 0) == 0);
    CHECK(dev->activate(&dev->v0, 1, 1) == 0);
    CHECK(dev->flush(dev, 0) == 0);
    Seen s = watch(dev, want, 2);
    CHECK(s.wrong == 0 && s.late == 0 && s.flushes == 1);
    CHECK(s.hz(0) > 45 && s.hz(0) < 55);
    CHECK(s.hz(1) > 90 && s.hz(1) < 110);

    // Change the speed while running, turn one off, lie the phone on its back
    CHECK(dev->batch(dev, 0, 0, 100000000, 0) == 0);
    CHECK(dev->activate(&dev->v0, 1, 0) == 0);
    axes(i2c, 0x1d, 0x28, 0, 0, 8197);
    usleep(300000);
    const float flat[2][3] = {{0, 0, 9.807f}, {0, 0, 0}};
    sensors_event_t old[32];
    dev->poll(&dev->v0, old, 32);
    s = watch(dev, flat, 2);
    CHECK(s.wrong == 0 && s.late == 0 && s.count[1] == 0);
    CHECK(s.hz(0) > 9 && s.hz(0) < 11);

    // poll sleeps while everything is off, and wakes when a sensor is turned on
    CHECK(dev->activate(&dev->v0, 0, 0) == 0);
    const int64_t asleep = boot_ns();
    std::thread later([&] { usleep(500000); dev->activate(&dev->v0, 0, 1); });
    int n = dev->poll(&dev->v0, old, 32);
    const double slept = (boot_ns() - asleep) / 1e9;
    later.join();
    printf("     poll slept %.2f s\n", slept);
    CHECK(n > 0 && slept > 0.5 && slept < 1.0);
    CHECK(dev->common.close(&dev->common) == 0);
    printf("SENSOR TEST %s\n", bad ? "FAILED" : "PASSED");
    if (getpid() == 1) reboot(RB_POWER_OFF);
    return bad;
}
