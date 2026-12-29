// qmi-probe /dev/bus/usb/BBB/DDD INTERFACE: over QMI, on a control interface no driver holds: turns
// the radio on, reads the card and the registration, opens and closes a data session with the APN of
// Claro Brazil (change it for another network). Build static: zig cc -target arm-linux-musleabihf -static.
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
  for (int i = 0; i < 400; i++) {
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
static int client(int service) {
  unsigned char want[] = {1, 1, 0, service}; int n, l; unsigned char *r, *v;
  return (r = ask(0, 0, 0x22, want, 4, &n)) && (v = find(r, n, 1, &l)) ? v[1] : -1;
}
static int failed(unsigned char* r, int n, const char* what) {
  int l; unsigned char* v = r ? find(r, n, 2, &l) : NULL;
  if (v && !v[0]) return 0;
  printf("%s: error %d\n", what, v ? v[2] | v[3] << 8 : -1); return 1;
}
int main(int argc, char** argv) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  fd = open(argv[1], O_RDWR); itf = atoi(argv[2]);
  if (fd < 0 || ioctl(fd, USBDEVFS_CLAIMINTERFACE, &itf)) { perror("claim"); return 1; }
  ctl(0x21, 0x22, 1, NULL, 0);
  int n, l; unsigned char *r, *v;
  ask(0, 0, 0x27, NULL, 0, &n);  // drop clients left from before
  int dms = client(2), uim = client(11), nas = client(3), wds = client(1);
  unsigned char online[] = {1, 1, 0, 0};
  r = ask(2, dms, 0x2e, online, 4, &n); failed(r, n, "radio on");
  if ((r = ask(2, dms, 0x2d, NULL, 0, &n)) && (v = find(r, n, 1, &l))) printf("operating mode: %d\n", v[0]);
  for (int i = 0; i < 6; i++) {
    sleep(3);
    if ((r = ask(11, uim, 0x2f, NULL, 0, &n)) && (v = find(r, n, 0x10, &l)) && l >= 10) {
      printf("card: state %d (1 = present), error %d, apps %d", v[9], v[13], l > 14 ? v[14] : 0);
      if (l > 16 && v[14]) printf(", first app type %d state %d (7 = ready, 2 = PIN wanted)", v[15], v[16]);
      puts("");
      if (l > 16 && v[14] && v[16] == 7) break;
    }
  }
  int registered = 0;
  for (int i = 0; i < 30 && !registered; i++) {
    sleep(3);
    if (!(r = ask(3, nas, 0x24, NULL, 0, &n)) || !(v = find(r, n, 1, &l))) continue;
    registered = v[0] == 1;
    if (registered || i % 5 == 0) {
      printf("registration %d (1 = yes, 2 = searching, 3 = denied), data attach %d, radio", v[0], v[2]);
      for (int k = 0; k < v[4]; k++) printf(" %d", v[5 + k]);
      if ((v = find(r, n, 0x12, &l))) printf(", network %d/%02d %.*s", v[0] | v[1] << 8, v[2] | v[3] << 8, v[4], v + 5);
      puts("  (radio: 4 GSM, 5 UMTS, 8 LTE)");
    }
  }
  if (!registered) return 2;
  static const char apn[] = "claro.com.br", who[] = "claro";
  unsigned char q[64]; int m = 0;
  #define TLV(t, p, len) (q[m] = t, q[m + 1] = len, q[m + 2] = 0, memcpy(q + m + 3, p, len), m += 3 + (len))
  unsigned char auth = 3, v4 = 4;
  TLV(0x14, apn, 12); TLV(0x16, &auth, 1); TLV(0x17, who, 5); TLV(0x18, who, 5); TLV(0x19, &v4, 1);
  r = ask(1, wds, 0x20, q, m, &n);
  if (failed(r, n, "data session")) {
    if (r && (v = find(r, n, 0x10, &l))) printf("call end reason %d\n", v[0] | v[1] << 8);
    return 3;
  }
  v = find(r, n, 1, &l); unsigned char handle[4]; memcpy(handle, v, 4);
  puts("data session: up");
  unsigned char mask[] = {0x10, 4, 0, 0xff, 0xff, 0, 0};
  if ((r = ask(1, wds, 0x2d, mask, 7, &n)) && (v = find(r, n, 0x1e, &l))) printf("address given: %d.x.x.x\n", v[3]);
  unsigned char stop[7] = {1, 4, 0}; memcpy(stop + 3, handle, 4);
  r = ask(1, wds, 0x21, stop, 7, &n); if (!failed(r, n, "closing")) puts("data session: closed");
  return 0;
}
