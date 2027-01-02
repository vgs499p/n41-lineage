/* Stands in for Android's init in the emulator (initramfs/test.sh): reports whether the
 * first stage left things as Android expects, and whether the kernel has what it needs. */
#include <errno.h>
#include <fcntl.h>
#include <linux/android/binder.h>
#include <linux/android/binderfs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

static int failed;

static void check(const char *what, int ok)
{
	dprintf(1, "<3>TEST %s: %s%s%s\n", ok ? "ok" : "FAIL", what, ok ? "" : ": ",
		ok ? "" : strerror(errno));
	failed |= !ok;
}

/* 1 when the computer's end of the serial port has carried this text. */
static int heard(const char *text)
{
	static char got[1 << 17];
	struct termios t;
	size_t n = 0;
	int fd = -1, i;

	for (i = 0; i < 200; i++) {
		ssize_t r = -1;

		if (fd < 0 && (fd = open("/dev/real/ttyACM0", O_RDONLY | O_NOCTTY | O_NONBLOCK)) >= 0 &&
		    !tcgetattr(fd, &t)) {
			cfmakeraw(&t);
			tcsetattr(fd, TCSANOW, &t);
		}
		if (fd >= 0)
			r = read(fd, got + n, sizeof(got) - 1 - n);
		if (r > 0) {
			n += r;
			got[n] = 0;
			if (strstr(got, text))
				break;
			if (n > sizeof(got) / 2) {	/* keep the end */
				memmove(got, got + n - 1000, 1001);
				n = 1000;
			}
			continue;
		}
		if (fd >= 0 && (!r || errno != EAGAIN)) {
			close(fd);
			fd = -1;
		}
		usleep(100000);
	}
	if (fd >= 0)
		close(fd);
	return i < 200;
}

/* The log over USB, where the kernel has a made-up USB cable (dummy_hcd): as it starts, and
 * again after the gadget was changed the way init.armv7.rc changes it. */
static void usb(void)
{
	static const char udc[] = "/config/usb_gadget/g1/UDC";
	int fd;

	if (access("/sys/class/udc/dummy_udc.0", F_OK))
		return;
	mkdir("/dev/real", 0755);
	mount("devtmpfs", "/dev/real", "devtmpfs", 0, NULL);
	check("log over USB", heard("starting Android"));
	check("configfs", !mount("none", "/config", "configfs", 0, NULL));
	mkdir("/config/usb_gadget/g1/functions/acm.more", 0770);
	fd = open(udc, O_WRONLY);
	check("gadget off the bus", fd >= 0 && write(fd, "\n", 1) == 1);
	close(fd);
	check("function added", !symlink("/config/usb_gadget/g1/functions/acm.more",
					 "/config/usb_gadget/g1/configs/b.1/f1"));
	fd = open(udc, O_WRONLY);
	check("gadget back", fd >= 0 && write(fd, "dummy_udc.0", 11) == 11);
	close(fd);
	dprintf(1, "<3>after the change\n");
	check("log over USB after the change", heard("after the change"));
}

static int cgroup(const char *name, const char *dir)
{
	mkdir(dir, 0755);
	return !mount("none", dir, "cgroup", 0, name);
}

int main(int argc, char **argv)
{
	struct binder_version v = { 0 };
	struct stat a, b;
	char word[4];
	int fd;

	check("called with selinux_setup", argc == 2 && !strcmp(argv[1], "selinux_setup"));
	check("FIRST_STAGE_STARTED_AT", getenv("FIRST_STAGE_STARTED_AT") != NULL);
	check("vendor image", !access("/vendor/marker", R_OK));
	fd = open("/vendor/replaced", O_RDONLY);
	check("replaced file", fd >= 0 && read(fd, word, 3) == 3 && !memcmp(word, "new", 3));
	check("firmware folder", !access("/vendor/firmware/marker", R_OK));
	fd = open("/data/written", O_CREAT | O_WRONLY, 0600);
	check("/data is writable", fd >= 0 && write(fd, "x", 1) == 1);
	check("/system is read-only", open("/written", O_CREAT | O_WRONLY, 0600) < 0 && errno == EROFS);
	check("/dev is its own mount", !stat("/dev", &a) && !stat("/", &b) && a.st_dev != b.st_dev);
	check("selinuxfs", !access("/sys/fs/selinux/enforce", F_OK));

	fd = syscall(385 /* memfd_create */, "t", 3 /* CLOEXEC | ALLOW_SEALING */);
	check("memfd with seals", fd >= 0 && !ftruncate(fd, 4096) && !fcntl(fd, 1033, 0x10));

	mkdir("/dev/binderfs", 0755);
	check("binderfs", !mount("binder", "/dev/binderfs", "binder", 0, "stats=global"));
	fd = open("/dev/binderfs/binder", O_RDWR | O_CLOEXEC);
	check("binder device", fd >= 0);
	check("binder protocol 8 (64-bit)", !ioctl(fd, BINDER_VERSION, &v) && v.protocol_version == 8);
	check("binder mmap", mmap(NULL, 1 << 20, PROT_READ, MAP_PRIVATE, fd, 0) != MAP_FAILED);
	check("hwbinder, vndbinder", !access("/dev/binderfs/hwbinder", F_OK) &&
				     !access("/dev/binderfs/vndbinder", F_OK));

	check("cgroup v1 cpu", cgroup("cpu", "/dev/cpuctl"));
	check("cgroup v1 cpuset", cgroup("cpuset,noprefix", "/dev/cpuset") && !access("/dev/cpuset/cpus", F_OK));
	check("cgroup v1 blkio", cgroup("blkio", "/dev/blkio"));
	check("cgroup v1 memory", cgroup("memory", "/dev/memcg"));
	check("bpffs", !mount("bpf", "/sys/fs/bpf", "bpf", 0, NULL));
	usb();

	dprintf(1, "<3>TEST RESULT %s\n", failed ? "FAIL" : "PASS");
	sleep(1);
	reboot(RB_AUTOBOOT);
	return 0;
}
