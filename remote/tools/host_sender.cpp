// PC test harness: streams assets.bin over RTP/JPEG using the same
// packetizer as the firmware.  g++ -O2 -I../S31_TestSrc_Remote host_sender.cpp
//   ../S31_TestSrc_Remote/rtp_jpeg.cpp -o host_sender
// ./host_sender assets.bin <dest-ip> <port> <seconds-per-test>
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <vector>

#include "rtp_jpeg.h"

struct Ctx { int fd; sockaddr_in dst; };
static bool sendPkt(const uint8_t *p, size_t n, void *c) {
  Ctx *x = (Ctx *)c;
  return sendto(x->fd, p, n, 0, (sockaddr *)&x->dst, sizeof x->dst) == (ssize_t)n;
}
static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char **argv) {
  if (argc < 5) { fprintf(stderr, "usage\n"); return 1; }
  FILE *f = fopen(argv[1], "rb");
  std::vector<uint8_t> a; int c; while ((c = fgetc(f)) != EOF) a.push_back(c);
  uint32_t nt, nf, doff; memcpy(&nt, &a[4], 4); memcpy(&nf, &a[8], 4); memcpy(&doff, &a[12], 4);
  const uint8_t *tests = &a[16], *frames = tests + nt * 52;
  Ctx ctx; ctx.fd = socket(AF_INET, SOCK_DGRAM, 0);
  ctx.dst.sin_family = AF_INET; ctx.dst.sin_port = htons(atoi(argv[3]));
  inet_pton(AF_INET, argv[2], &ctx.dst.sin_addr);
  double per = atof(argv[4]);
  rtpjpeg::Sender tx(0x5331u);
  for (uint32_t t = 0; t < nt; t++) {
    const uint8_t *T = tests + t * 52;
    char name[33] = {0}; memcpy(name, T, 32);
    uint16_t w, h, fps; uint32_t first, count;
    memcpy(&w, T + 32, 2); memcpy(&h, T + 34, 2); memcpy(&fps, T + 36, 2);
    memcpy(&first, T + 40, 4); memcpy(&count, T + 44, 4);
    printf("test %u: %s %ux%u %u fps, %u frames\n", t + 1, name, w, h, fps, count);
    double t0 = now(); int k = 0; long pk = 0;
    while (now() - t0 < per) {
      uint32_t idx = first + (k % count), off, len;
      memcpy(&off, frames + idx * 8, 4); memcpy(&len, frames + idx * 8 + 4, 4);
      rtpjpeg::JpegInfo ji{};
      auto r = rtpjpeg::parse(&a[doff + off], len, ji);
      if (r != rtpjpeg::PARSE_OK) { printf("parse error: %s\n", rtpjpeg::parseResultName(r)); return 2; }
      uint32_t ts = (uint32_t)((now() * 90000.0));
      pk += tx.sendFrame(ji, ts, sendPkt, &ctx);
      k++;
      double next = t0 + (double)k / fps;
      while (now() < next) usleep(500);
    }
    printf("  sent %d frames, %ld packets\n", k, pk);
  }
  return 0;
}
