/* The first stage: what Android's own first_stage_init does, but for images that are
 * files on the Linux partition instead of partitions of their own (the flash has one
 * Linux root, next to iOS). Then Android's init goes on with selinux_setup.
 *
 * Kernel command line:
 *   root=PARTUUID=...           the ext4 partition, as Orchard's boot contract has it (or a device)
 *   android.dir=/android             folder on it with system.img, vendor.img and data/
 *
 * The kernel's messages of each start are kept in android.dir/boot.log (the start before in
 * boot.log.old), to be read from another system when Android did not come up. They are also
 * sent live to a computer on the dock connector, as a serial port (USB ACM) that stays when
 * Android adds adb to the same gadget (init.armv7.rc).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <grp.h>
#include <linux/loop.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define AID_READPROC 3009
#define SEC (MS_NOEXEC | MS_NOSUID | MS_NODEV)

static int kmsg = -1;

static void say(const char *fmt, ...)
{
	char b[512];
	va_list ap;
	int n = snprintf(b, sizeof(b), "<3>first-stage: ");

	va_start(ap, fmt);
	vsnprintf(b + n, sizeof(b) - n, fmt, ap);
	va_end(ap);
	if (kmsg >= 0 && write(kmsg, b, strlen(b)) < 0)
		return;
}

/* The reason stays on the screen for a while; then the phone goes back to iOS. */
static void __attribute__((noreturn)) die(const char *what)
{
	say("%s: %s. Restarting in 60 s\n", what, strerror(errno));
	sleep(60);
	reboot(RB_AUTOBOOT);
	for (;;)
		pause();
}

static void mnt(const char *src, const char *dst, const char *type, unsigned long fl, const char *opt)
{
	if (mount(src, dst, type, fl, opt))
		die(dst);
}

static void node(const char *path, mode_t mode, int maj, int min)
{
	if (mknod(path, S_IFCHR | mode, makedev(maj, min)) && errno != EEXIST)
		die(path);
}

static void arg(const char *cmdline, const char *key, char *out, size_t size)
{
	const char *p = cmdline;
	size_t k = strlen(key);

	while ((p = strstr(p, key))) {
		if (p == cmdline || p[-1] == ' ') {
			size_t n = strcspn(p + k, " \n");

			if (n >= size)
				n = size - 1;
			memcpy(out, p + k, n);
			out[n] = 0;
			return;
		}
		p += k;
	}
}

/* PARTUUID=... -> /dev/NAME, from sysfs. 1 if found. */
static int by_partuuid(const char *uuid, char *dev, size_t size)
{
	DIR *d = opendir("/sys/class/block");
	struct dirent *e;
	int found = 0;

	while (d && !found && (e = readdir(d))) {
		char p[320], line[128];
		FILE *f;

		snprintf(p, sizeof(p), "/sys/class/block/%s/uevent", e->d_name);
		f = fopen(p, "re");
		while (f && fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\n")] = 0;
			if (!strncmp(line, "PARTUUID=", 9) && !strcasecmp(line + 9, uuid)) {
				snprintf(dev, size, "/dev/%s", e->d_name);
				found = 1;
			}
		}
		if (f)
			fclose(f);
	}
	if (d)
		closedir(d);
	return found;
}

/* A process of its own that stays behind Android and copies /dev/kmsg to a file. */
static void keep_log(const char *dir)
{
	char file[256], old[260], rec[8192];
	size_t total = 0;
	int in, out, fd, unsynced = 0;

	snprintf(file, sizeof(file), "/host%s/boot.log", dir);
	snprintf(old, sizeof(old), "%s.old", file);
	rename(file, old);
	in = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	out = open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (in < 0 || out < 0 || fork()) {	/* no log is no reason not to start */
		close(in);
		close(out);
		return;
	}
	setsid();
	if ((fd = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC)) >= 0 &&
	    write(fd, "-1000", 5) == 5)
		close(fd);
	/* A crash loop must not fill the flash. */
	while (total < 32 << 20) {
		ssize_t n = read(in, rec, sizeof(rec));

		if (n > 0) {
			if (write(out, rec, n) != n)
				break;
			total += n;
			if (++unsynced < 64)
				continue;
		} else if (n < 0 && errno == EPIPE) {
			continue;	/* some were overwritten before we read them */
		} else if (n == 0 || errno != EAGAIN) {
			break;
		}
		if (unsynced)
			fdatasync(out);
		unsynced = 0;
		if (n < 0)
			poll(&(struct pollfd){ .fd = in, .events = POLLIN }, 1, -1);
	}
	fdatasync(out);
	_exit(0);
}

static void put(const char *path, const char *value)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);

	if (fd < 0 || write(fd, value, strlen(value)) < 0)
		say("%s: %s\n", path, strerror(errno));
	if (fd >= 0)
		close(fd);
}

/* A serial port that writes raw, so that nothing comes back to it as an echo. */
static int open_port(void)
{
	struct termios t;
	int fd = open("/log.tty", O_WRONLY | O_NOCTTY | O_CLOEXEC);

	if (fd >= 0 && !tcgetattr(fd, &t)) {
		cfmakeraw(&t);
		tcsetattr(fd, TCSANOW, &t);
	}
	return fd;
}

#define GADGET "/config/usb_gadget/g1"

/* The gadget Android's init will find and add adb to, and a process that feeds its serial
 * port. A computer that is not reading yet gets what the kernel still remembers. */
static void usb_log(const char *hardware)
{
	char product[64] = "Android";
	char udc[128] = "", rec[8192];
	struct stat st;
	int i, in, out = -1;

	in = open("/sys/firmware/devicetree/base/model", O_RDONLY | O_CLOEXEC);
	if (in >= 0) {
		ssize_t n = read(in, product, sizeof(product) - 1);

		if (n > 0)
			product[n] = 0;
		close(in);
	}
	mkdir("/config", 0755);
	if (mount("none", "/config", "configfs", 0, NULL))
		return;
	mkdir(GADGET, 0770);
	put(GADGET "/idVendor", "0x18d1");
	put(GADGET "/idProduct", "0x4ee7");
	/* Several functions, each described by its interfaces */
	put(GADGET "/bDeviceClass", "0xEF");
	put(GADGET "/bDeviceSubClass", "0x02");
	put(GADGET "/bDeviceProtocol", "0x01");
	mkdir(GADGET "/strings/0x409", 0770);
	put(GADGET "/strings/0x409/serialnumber", hardware);
	put(GADGET "/strings/0x409/product", product);
	mkdir(GADGET "/functions/acm.log", 0770);
	mkdir(GADGET "/configs/b.1", 0770);
	/* Android removes f1 to f3 when it changes functions; this name stays. */
	if (symlink(GADGET "/functions/acm.log", GADGET "/configs/b.1/log"))
		say("no USB log: %s\n", strerror(errno));

	for (i = 0; i < 30 && !udc[0]; i++) {
		DIR *d = opendir("/sys/class/udc");
		struct dirent *e;

		while (d && !udc[0] && (e = readdir(d)))
			if (e->d_name[0] != '.')
				snprintf(udc, sizeof(udc), "%.*s", (int)sizeof(udc) - 1, e->d_name);
		if (d)
			closedir(d);
		if (!udc[0])
			usleep(100000);
	}
	if (udc[0])
		put(GADGET "/UDC", udc);
	umount2("/config", MNT_DETACH);
	/* A node of its own: /dev is taken down before Android starts. */
	for (i = 0; udc[0] && i < 20 && stat("/dev/ttyGS0", &st); i++)
		usleep(100000);
	if (!udc[0] || stat("/dev/ttyGS0", &st) || mknod("/log.tty", S_IFCHR | 0600, st.st_rdev)) {
		say("no USB log\n");
		return;
	}
	in = open("/dev/kmsg", O_RDONLY | O_CLOEXEC);
	if (in < 0 || fork()) {
		close(in);
		return;
	}
	setsid();
	for (;;) {
		ssize_t n = read(in, rec, sizeof(rec)), done = 0;

		if (n < 0 && errno == EPIPE)
			continue;
		if (n <= 0)
			_exit(0);
		while (done < n) {
			ssize_t w = out < 0 ? -1 : write(out, rec + done, n - done);

			if (w > 0) {
				done += w;
				continue;
			}
			/* Hung up: the gadget was taken off the bus to change it. */
			if (out >= 0) {
				close(out);
				usleep(500000);
			}
			while ((out = open_port()) < 0)
				usleep(500000);
		}
	}
}

static void loop_mount(int n, const char *dir, const char *image, const char *dst)
{
	char dev[32], file[256];
	struct loop_info64 info = { .lo_flags = LO_FLAGS_READ_ONLY | LO_FLAGS_AUTOCLEAR };
	int ffd, lfd;

	snprintf(file, sizeof(file), "/host%s/%s", dir, image);
	snprintf(dev, sizeof(dev), "/dev/loop%d", n);
	if ((ffd = open(file, O_RDONLY | O_CLOEXEC)) < 0)
		die(file);
	if ((lfd = open(dev, O_RDONLY | O_CLOEXEC)) < 0 || ioctl(lfd, LOOP_SET_FD, ffd) ||
	    ioctl(lfd, LOOP_SET_STATUS64, &info))
		die(dev);
	/* Or memory holds what is read twice: as the image file and as the files in it */
	if (ioctl(lfd, LOOP_SET_DIRECT_IO, 1UL))
		say("%s: no direct reads (%s)\n", dev, strerror(errno));
	mnt(dev, dst, "ext4", MS_RDONLY, NULL);
	close(lfd);
	close(ffd);
	say("%s on %s\n", file, dst);
}

/* Bring-up: a file /over/PATH of the initramfs, or android.dir/over/PATH on the flash, is shown
 * in place of /PATH of the images. */
static size_t over_length;

static int over(const char *path, const struct stat *st, int type, struct FTW *f)
{
	char target[512];

	(void)st;
	(void)f;
	if (type == FTW_F) {
		snprintf(target, sizeof(target), "/system%s", path + over_length);
		say("%s in place of the image's: %s\n", target,
		    mount(path, target, NULL, MS_BIND, NULL) ? strerror(errno) : "ok");
	}
	return 0;
}

int main(void)
{
	static char cmdline[4096];
	char root[128] = "/dev/applesftl0p4", dir[128] = "/android", hardware[32] = "android", dev[300], path[256], t[32];
	gid_t groups[] = { AID_READPROC };
	struct timespec now;
	struct stat st;
	int fd, i, debug;

	clock_gettime(CLOCK_BOOTTIME, &now);
	umask(0);
	mkdir("/dev", 0755);
	mkdir("/proc", 0755);
	mkdir("/sys", 0755);
	mkdir("/host", 0755);
	mkdir("/system", 0755);
	mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
	kmsg = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	mnt("proc", "/proc", "proc", 0, NULL);
	mnt("sysfs", "/sys", "sysfs", 0, NULL);
	fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
	if (fd < 0 || read(fd, cmdline, sizeof(cmdline) - 1) < 0)
		die("/proc/cmdline");
	close(fd);
	arg(cmdline, "androidboot.hardware=", hardware, sizeof(hardware));
	usb_log(hardware);
	arg(cmdline, "root=", root, sizeof(root));
	arg(cmdline, "android.dir=", dir, sizeof(dir));

	/* The flash's maps take a few seconds to load. */
	for (i = 0; i < 300; i++) {
		int have = 1;

		if (!strncmp(root, "PARTUUID=", 9))
			have = by_partuuid(root + 9, dev, sizeof(dev));
		else
			snprintf(dev, sizeof(dev), "%s", root);
		if (have && !stat(dev, &st) && S_ISBLK(st.st_mode))
			break;
		usleep(100000);
	}
	if (i == 300) {
		errno = ENODEV;
		die(root);
	}
	mnt(dev, "/host", "ext4", MS_NOATIME, NULL);
	say("%s on /host\n", dev);
	keep_log(dir);

	loop_mount(0, dir, "system.img", "/system");
	loop_mount(1, dir, "vendor.img", "/system/vendor");
	/* Apple's files, which every process that draws reads. Orchard's installer puts
	 * them here for every system. */
	if (!stat("/host/lib/firmware", &st))
		mnt("/host/lib/firmware", "/system/vendor/firmware", NULL, MS_BIND, NULL);
	else
		say("no /lib/firmware on %s: no GPU\n", dev);

	over_length = strlen("/over");
	nftw("/over", over, 8, FTW_PHYS);
	snprintf(path, sizeof(path), "/host%s/over", dir);
	over_length = strlen(path);
	nftw(path, over, 8, FTW_PHYS);

	snprintf(path, sizeof(path), "/host%s/data", dir);
	if (mkdir(path, 0771) && errno != EEXIST)
		die(path);
	mnt(path, "/system/data", NULL, MS_BIND, NULL);
	mnt(NULL, "/system/data", NULL, MS_BIND | MS_REMOUNT | MS_NOSUID | MS_NODEV | MS_NOATIME, NULL);

	/* Bring-up: a script for the service early-debug, in an initramfs that has one */
	debug = open("/debug.sh", O_RDONLY | O_CLOEXEC);

	/* The images are the root from here. /host stays mounted out of sight. */
	umount2("/proc", MNT_DETACH);
	umount2("/sys", MNT_DETACH);
	umount2("/dev", MNT_DETACH);
	if (chdir("/system") || mount(".", "/", NULL, MS_MOVE, NULL) || chroot(".") || chdir("/"))
		die("switch root");

	/* As FirstStageMain() in system/core/init/first_stage_init.cpp */
	clearenv();
	setenv("PATH", "/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:"
		       "/system_ext/bin:/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin", 1);
	mnt("tmpfs", "/dev", "tmpfs", MS_NOSUID, "mode=0755");
	if (debug >= 0) {
		static char script[16384];
		ssize_t n = read(debug, script, sizeof(script));

		fd = open("/dev/early-debug.sh", O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (n <= 0 || fd < 0 || write(fd, script, n) != n)
			say("no debug script\n");
		close(fd);
		close(debug);
	}
	mkdir("/dev/pts", 0755);
	mkdir("/dev/socket", 0755);
	mkdir("/dev/dm-user", 0755);
	mnt("devpts", "/dev/pts", "devpts", 0, NULL);
	mnt("proc", "/proc", "proc", 0, "hidepid=2,gid=3009");
	chmod("/proc/cmdline", 0440);
	chmod("/proc/bootconfig", 0440);
	setgroups(1, groups);
	mnt("sysfs", "/sys", "sysfs", 0, NULL);
	mnt("selinuxfs", "/sys/fs/selinux", "selinuxfs", 0, NULL);
	node("/dev/kmsg", 0600, 1, 11);
	node("/dev/kmsg_debug", 0622, 1, 11);
	node("/dev/random", 0666, 1, 8);
	node("/dev/urandom", 0666, 1, 9);
	node("/dev/ptmx", 0666, 5, 2);
	node("/dev/null", 0666, 1, 3);
	mnt("tmpfs", "/mnt", "tmpfs", SEC, "mode=0755,uid=0,gid=1000");
	mkdir("/mnt/vendor", 0755);
	mkdir("/mnt/product", 0755);
	mnt("tmpfs", "/debug_ramdisk", "tmpfs", SEC, "mode=0755,uid=0,gid=0");
	mnt("tmpfs", "/second_stage_resources", "tmpfs", SEC, "mode=0755,uid=0,gid=0");

	snprintf(t, sizeof(t), "%lld", (long long)now.tv_sec * 1000000000LL + now.tv_nsec);
	setenv("FIRST_STAGE_STARTED_AT", t, 1);

	fd = open("/dev/null", O_RDWR);
	dup2(fd, 0);
	fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	dup2(fd, 1);
	dup2(fd, 2);
	say("starting Android\n");
	execl("/system/bin/init", "/system/bin/init", "selinux_setup", (char *)NULL);
	die("/system/bin/init");
}
