/* SPDX-License-Identifier: GPL-3.0-only */
/* USB AUDIO IN (usb.c, FW_USB_PLAY) against clocks that do not agree: the host sends a packet a ms (the 44.1 pattern)
 * by its clock, the FM-1 renders 256-sample blocks at RATE by its own, each starting up to LATE ms late (a heavy sound,
 * a block ahead). A 1 kHz sine goes in; after 10 s of settling it must come out at 1 kHz by the FM-1's clock, clean, with
 * nothing dropped, skipped or run dry. Then the stream stops and comes back; and rx's stereo is summed to mono. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#define FELUCCA_UAC 1
#define FW_USB_PLAY 1
static void fm1_delay_ms(uint32_t ms) { (void)ms; }
#include "usb.c"

#define SECS 40
static int16_t out[44400 * SECS];
static double ph;
static uint32_t acc;
static void packet(int on)                           /* as usb_play_rx puts it in the ring */
{
    uint32_t n = 44, i;
    if ((acc += 100) >= 1000) acc -= 1000, n++;
    usb_play_tick();
    usb_play_tick();                                 /* (TIMER5: two a ms) */
    if (!on) return;
    pb.quiet = 0;
    if (pb.run < PB_SETTLE) pb.run++;
    if (PB_N - (pb_w - pb_r) < n) { pb.drops++; return; }
    for (i = 0; i < n; i++, ph += 1000.0 / 44100.0)
        pb_ring[(pb_w + i) & (PB_N - 1u)] = (int16_t)lrint(sin(2 * M_PI * ph) * 16000);
    pb_w += n;
}
static int run(double rate, double late)
{
    double tp = 0, blk = 0, err = 0, sig = 0, w = 2 * M_PI * 1000.0 / rate;
    long nout = 0, i, a;
    uint32_t lo = 9999, hi = 0, bad;
    memset(&pb, 0, sizeof pb);
    pb_w = pb_r = 0; ph = 0; acc = 0;
    pb.on = 1;
    srand(1);
    while (blk < SECS) {
        double st = blk + late * 0.001 * rand() / RAND_MAX;
        int got;
        while (tp <= st) packet(1), tp += 0.001;
        if (blk > 10) { uint32_t f = pb_w - pb_r; if (f < lo) lo = f; if (f > hi) hi = f; }
        got = usb_play_begin() ? usb_play_take(out + nout, 256) : 0;
        for (i = got; i < 256; i++) out[nout + i] = 0;
        nout += 256;
        blk += 256.0 / rate;
        if (blk > 10 && blk < 10 + 256.0 / rate) pb.drops = pb.dry = pb.skips = 0;
    }
    a = (long)(rate * 12);
    {   /* its frequency by the FM-1's clock, then a sine's next sample from the two before */
        long z = 0; double f0 = 0, f1 = 0;
        for (i = a; i < nout; i++)
            if (out[i - 1] < 0 && out[i] >= 0) {
                double at = i - 1 + (double)-out[i - 1] / (out[i] - out[i - 1]);
                if (!z++) f0 = at;
                f1 = at;
            }
        w = (z - 1) / (f1 - f0) * rate;
    }
    {
        double k = 2 * cos(2 * M_PI * w / rate);
        for (i = a; i < nout; i++) { double e = out[i] - (k * out[i - 1] - out[i - 2]); err += e * e; sig += (double)out[i] * out[i]; }
    }
    bad = pb.drops + pb.dry + pb.skips;
    printf("  %.0f Hz, blocks up to %.1f ms late: %.3f Hz, residual %.1f dB, fill %u..%u, drops %u dry %u skips %u\n",
           rate, late, w, 10 * log10(err / sig), lo, hi, pb.drops, pb.dry, pb.skips);
    return !bad && fabs(w - 1000.0) < 0.1 && 10 * log10(err / sig) < -60.0;
}
static double edge(const int16_t *o, int n)          /* the sharpest corner, against the 1 kHz tone's own */
{
    double m = 0; int i;
    for (i = 2; i < n; i++) { double e = fabs((double)o[i] - 2.0 * o[i - 1] + o[i - 2]); if (e > m) m = e; }
    return m / (16000 * pow(2 * sin(M_PI * 1000 / 44145), 2));
}
/* a loud tone cut dead, at every phase; then a waking phone's bursts (30 ms of it, three times): no corner sharper than
 * the tone has, and not a sample of the bursts */
static int cut(void)
{
    static int16_t o[256 * 400];
    int k, ok = 1; double worst = 0;
    for (k = 0; k < 40; k++) {
        int b, ms = 0, loud = 0, last = 0, i;
        double t = 0;
        memset(&pb, 0, sizeof pb); pb_w = pb_r = 0; ph = k * 0.025; acc = 0; pb.on = 1;
        for (b = 0; b < 400; b++) {
            int got, stop_ms = 700 + k % 7;
            for (t += 256.0 / 44.145; ms < t; ms++)
                packet(ms < stop_ms || (ms > 1200 && ms < 1500 && ms % 100 < 30));
            if (k & 1 && ms > stop_ms + 1) pb.quiet = PB_QUIET;      /* (or by SET_INTERFACE 0) */
            got = usb_play_begin() ? usb_play_take(o + 256 * b, 256) : 0;
            for (i = got; i < 256; i++) o[256 * b + i] = 0;
            for (i = 0; i < 256; i++) if (abs(o[256 * b + i]) > 2) { if (ms > 1190) loud++; else last = 256 * b + i; }
        }
        i = last - 2000;
        { double e = edge(o + i, 3000); if (e > worst) worst = e; }
        ok &= !loud;
    }
    printf("  cut dead: sharpest corner %.2f x the tone's; waking bursts heard: %s\n", worst, ok ? "none" : "SOME");
    return ok && worst < 1.3;
}
static int stop(void)                                /* the cable out for a second: silence, then primed again */
{
    int i, quiet = 0, got = 0;
    int16_t d[256];
    pb.quiet = PB_QUIET;
    for (i = 0; i < 170; i++) { usb_play_tick(); quiet = !usb_play_begin() || !usb_play_take(d, 256); }
    for (i = 0; i < 400; i++) { int k; for (k = 0; k < 6 - (i % 5 == 0); k++) packet(1); got = usb_play_begin() ? usb_play_take(d, 256) : 0; }
    printf("  stopped: %s; back: %d of 256\n", quiet ? "silent" : "NOT SILENT", got);
    return quiet && got == 256;
}
int main(void)
{
    int ok = run(44117.6, 0) & run(44145, 0) & run(44180, 0) & run(44145, 3) & run(44145, 5.8) & run(44180, 8);
    ok &= stop();
    ok &= cut();
    printf(ok ? "uac-play: ok\n" : "uac-play: FAILED\n");
    return !ok;
}
