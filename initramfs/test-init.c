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
#include <unistd.h>

static int failed;

static void check(const char *what, int ok)
{
	dprintf(1, "<3>TEST %s: %s%s%s\n", ok ? "ok" : "FAIL", what, ok ? "" : ": ",
		ok ? "" : strerror(errno));
	failed |= !ok;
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
	int fd;

	check("called with selinux_setup", argc == 2 && !strcmp(argv[1], "selinux_setup"));
	check("FIRST_STAGE_STARTED_AT", getenv("FIRST_STAGE_STARTED_AT") != NULL);
	check("vendor image", !access("/vendor/marker", R_OK));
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

	dprintf(1, "<3>TEST RESULT %s\n", failed ? "FAIL" : "PASS");
	sleep(1);
	reboot(RB_AUTOBOOT);
	return 0;
}
