// qmi-probe /dev/bus/usb/BBB/DDD INTERFACE: a few read-only questions to the modem over QMI, on a
// control interface no driver holds. Build static: zig cc -target arm-linux-musleabihf -static.
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
static int fd, itf;
static int ctl(int type, int req, int value, void* data, int len) {
  struct usbdevfs_ctrltransfer c = {type, req, value, itf, len, 500, data};
  return ioctl(fd, USBDEVFS_CONTROL, &c);
}
// Sends one request; returns the response's TLVs, or NULL.
static unsigned char* ask(int service, int client, int id, const void* tlv, int n, int* out) {
  static unsigned char b[4096]; static int tx;
  int h = service ? 3 : 2, len = 5 + h + 4 + n; tx++;
  memset(b, 0, sizeof b); b[0] = 1; b[1] = len; b[4] = service; b[5] = client;
  b[7] = tx; unsigned char* m = b + 6 + h; m[0] = id; m[1] = id >> 8; m[2] = n;
  if (n) memcpy(m + 4, tlv, n);
  if (ctl(0x21, 0, 0, b, len + 1) < 0) { perror("send"); return NULL; }
  for (int i = 0; i < 50; i++) {
    usleep(100000);
    int r = ctl(0xa1, 1, 0, b, sizeof b);
    if (r < 6 + h + 4 || b[4] != service || b[7] != (tx & 0xff)) continue;
    m = b + 6 + h;
    if ((m[0] | m[1] << 8) != id) continue;
    *out = m[2] | m[3] << 8; return m + 4;
  }
  printf("no answer to %d/0x%04x\n", service, id); return NULL;
}
static unsigned char* find(unsigned char* p, int n, int type, int* len) {
  for (int i = 0; i + 3 <= n; i += 3 + (p[i + 1] | p[i + 2] << 8))
    if (p[i] == type) { *len = p[i + 1] | p[i + 2] << 8; return p + i + 3; }
  return NULL;
}
int main(int argc, char** argv) {
  fd = open(argv[1], O_RDWR); itf = atoi(argv[2]);
  if (fd < 0 || ioctl(fd, USBDEVFS_CLAIMINTERFACE, &itf)) { perror("claim"); return 1; }
  ctl(0x21, 0x22, 1, NULL, 0);
  int n, l; unsigned char *r, *v;
  if (!(r = ask(0, 0, 0x21, NULL, 0, &n))) return 1;
  if ((v = find(r, n, 1, &l))) { printf("QMI answers: %d services:", v[0]);
    for (int i = 0; i < v[0]; i++) printf(" %d(%d.%d)", v[1 + i * 5], v[2 + i * 5], v[4 + i * 5]); puts(""); }
  unsigned char want[] = {1, 1, 0, 2};
  if (!(r = ask(0, 0, 0x22, want, 4, &n)) || !(v = find(r, n, 1, &l))) return 1;
  int cid = v[1];
  if ((r = ask(2, cid, 0x2d, NULL, 0, &n)) && (v = find(r, n, 1, &l))) printf("operating mode: %d\n", v[0]);
  if ((r = ask(2, cid, 0x23, NULL, 0, &n)) && (v = find(r, n, 1, &l))) printf("firmware: %.*s\n", l, v);
  if ((r = ask(2, cid, 0x25, NULL, 0, &n)))  // only whether there is one: the number is private
    printf("IMEI: %s\n", find(r, n, 0x11, &l) ? "the modem reports one" : "none");
  unsigned char give[] = {1, 2, 0, 2, cid}; ask(0, 0, 0x23, give, 5, &n);
  return 0;
}
