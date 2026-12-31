/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* USB full-speed device on USB0: a class-compliant USB-MIDI interface.
 * All SIE traffic happens in usb_poll(), called from the TIMER5 ISR at 2 kHz,
 * so INDEX is never shared and no USB IRQ is needed. MIDI in goes to a ring
 * the audio ISR drains; MIDI out comes from a ring the audio ISR fills.
 * SysEx F0 22 24 35 7D F7 (soft key) asks the main loop to enter UBOOT.
 * VID 0x1209 / PID 0x0001 is the pid.codes test id.
 * FELUCCA_CDC=1 adds a CDC-ACM serial function (IAD composite: EP2 notify,
 * EP3 bulk data) for the console in console.c.
 * FELUCCA_UAC=1 adds a USB audio input (UAC1, class compliant; ported from Felucca 1.0): the master
 * output as 16-bit stereo at 44.1 kHz on an isochronous asynchronous IN endpoint (EP4), so a
 * computer can record the FM-1 over the cable. The audio ISR fills a ring (uac_render_start,
 * uac_tap); uac_service sends one packet per USB frame from the TIMER5 ISR, nested in the render
 * too (main_fm1.c). The update loader leaves it off: MIDI only. */
#include "../hal/fm1_usb.h"   /* registers; relative, so the loader and the host tests find it too */
#ifndef FELUCCA_CDC
#define FELUCCA_CDC 0
#endif
#ifndef FELUCCA_UAC
#define FELUCCA_UAC 0
#endif
#ifndef FW_USB_PLAY
#define FW_USB_PLAY 0              /* 1: the host can play audio to the FM-1 (needs FELUCCA_UAC, not FELUCCA_CDC: EP3) */
#endif
#if FW_USB_PLAY && (FELUCCA_CDC || !FELUCCA_UAC)
#error "FW_USB_PLAY: beside the recording (FELUCCA_UAC), without the serial console (FELUCCA_CDC has EP3)"
#endif
enum { S_FADDR = 0, S_POWER = 1, S_INTRTX1 = 2, S_INTRTX2 = 3, S_INTRRX1 = 4, S_INTRRX2 = 5, S_INTRUSB = 6,
       S_INTRTX1E = 7, S_INTRTX2E = 8, S_INTRRX1E = 9, S_INTRRX2E = 10, S_INTRUSBE = 11, S_FRAME1 = 12,
       S_FRAME2 = 13, S_INDEX = 14,
       S_TXMAXP = 16, S_CSR0 = 17, S_TXCSR1 = 17, S_TXCSR2 = 18, S_RXMAXP = 19, S_RXCSR1 = 20, S_RXCSR2 = 21,
       S_COUNT0 = 22, S_RXCOUNT1 = 22, S_RXCOUNT2 = 23 };

static uint8_t ep0buf[64 + 4] __attribute__((aligned(4)));
static uint8_t ep1tx[64] __attribute__((aligned(4)));
static uint8_t ep1rx[64 + 4] __attribute__((aligned(4)));
#if FELUCCA_CDC
static uint8_t ep2tx[8] __attribute__((aligned(4)));
static uint8_t ep3tx[64] __attribute__((aligned(4)));
static uint8_t ep3rx[64 + 4] __attribute__((aligned(4)));
/* serial rings: in = host -> console (ISR writes), out = console -> host (ISR reads) */
#define CI_N 256u
#define CO_N 2048u
static uint8_t cdc_in[CI_N], cdc_out[CO_N];
static volatile uint32_t ci_w, ci_r, co_w, co_r;
static struct {
    uint8_t line[7];             /* line coding: just stored and echoed back */
    volatile uint8_t dtr;        /* host has the port open */
    uint8_t e0_rx;               /* SET_LINE_CODING data stage pending */
    uint8_t rx_pend;             /* EP3 OUT packet seen, not yet taken (the ring was full) */
    uint32_t rx_pkts, tx_pkts;
} cdc = {{0x00, 0xC2, 0x01, 0x00, 0, 0, 8}};   /* 115200 8N1 */
#endif

#if FELUCCA_UAC
/* USB audio input. The FM-1's I2S clock is its own (~44,145 Hz on X0X, measured), not the host's
 * 44,100. Felucca sends what its ring holds, 44 or 45 frames a 1 ms packet and a frame more or less
 * to hold the ring's fill, so the host sees a device running at 44,145: a recorder is happy, but an
 * app passing the input straight to an output (Hosting AU) has two clocks and no drift correction,
 * and drops or repeats a little every few seconds. X0X resamples instead (cubic, in uac_tap) and
 * sends exactly the 44.1 pattern: to the host the FM-1 runs at its own USB clock.
 * The fill is taken just before each 256-frame block goes in (the ring's low point: a half adds two
 * blocks back to back, every 11.6 ms), the lowest over UA_WIN blocks (~190 ms) is steered to UA_MID
 * by the resampler's step, proportional plus a learned trim (the clocks' drift). */
#define UA_N 2048u               /* ring, frames (16-bit L | R << 16); a power of two: a half adds 512 */
#define UA_HALF 256u             /* frames one engine_render adds (main_fm1.c REND_FRAMES; two per half) */
#define UA_PRIME 460u            /* silence ahead of the first render: UA_MID and the most it can take */
#define UA_MID 200               /* the window's lowest fill, steered here: a busy bar's renders swing the
                                  * low point by ~200 frames (measured), and latency is cheap for a recorder */
#define UA_WIN 32u               /* renders per window (~185 packets) */
#define UA_MAXF 46u              /* frames in the largest packet */
#define UAC_MAXP (UA_MAXF * 4u)
#define UAC_RATE 44100u
_Static_assert(UA_PRIME + 4u * UA_HALF + UA_HALF + UA_MAXF < UA_N, "the ring holds a start, two renders and a packet");
static uint32_t ua_ring[UA_N];
static volatile uint32_t ua_w, ua_r;
static uint32_t ep4tx[2][UA_MAXF] __attribute__((aligned(4)));   /* alternate: the DMA may still read the last */
static uint8_t ep4_k;
static struct {
    volatile uint8_t alt;        /* streaming interface setting: 1 = the host records */
    volatile uint8_t go;         /* the ring is primed: the consumer reads it (0: silence packets) */
    volatile uint8_t flowing;    /* the host takes our packets (it may set alt 1 well before it reads) */
    uint8_t queued;              /* a packet was queued since the stream (re)started */
    uint8_t feed;                /* this render feeds the ring (sampled when it starts) */
    uint8_t wait;                /* polls the queued packet has waited */
    uint8_t e0_rx;               /* SET_CUR sampling frequency: data stage pending */
    volatile uint32_t fill_min;  /* the lowest fill over the last window (just before a block went in) */
    uint32_t win_min, win_n;     /* the window so far */
    float rs_step, rs_trim;      /* the resampler: input frames per output frame; its learned drift */
    float rs_pos;                /* the next output's place after the second-newest input frame */
    float rs_h[8];               /* the last four input frames, L R interleaved, oldest first */
    uint32_t acc;                /* 44.1 frames per ms: 0.1 frame steps */
    uint32_t last;               /* the last frame sent, repeated on an underrun */
    uint32_t starts, pkts, frames;               /* frames in packets sent from the ring */
    uint32_t underruns, overruns, missed;        /* glitches: ring empty (repeat), ring full (drop), no packet ready */
    uint32_t stalls;                             /* the host stopped reading for > 20 ms (alt still 1) */

    uint32_t fill_lo, fill_hi;                   /* range of fill_min since the stream started */
    uint32_t windows;

} uac;
#endif

#if FW_USB_PLAY
/* USB AUDIO IN (a phone or a computer plays to the FM-1: the drones' AUDIO IN), from FM1_AudioBase 0.1 (stevexfer,
 * GPL-3.0-only; after FM1_FjordLead's FELUCCA_UAC_OUT), here at 44.1 kHz and mono. The host's packets (44 or 45 frames
 * a ms, by its clock) go to a ring, summed to mono; the audio ISR reads it at the codec's rate, which is not locked to
 * USB (~44,145 Hz measured), so the reader resamples: PB_STEP0 ring frames per output frame, a little more or less by
 * how far the ring's fill is from PB_TARGET (4 points, Catmull-Rom: no drop, no repeat). The fill is taken when a
 * render starts and smoothed over 64 renders. Renders start up to a block late (main_fm1.c renders a block ahead): the fill
 * swings by as much about PB_TARGET, which leaves it room both ways */
#define PB_RATE 44100u
#define PB_MAXF 46u                                      /* frames in the largest packet: 45 + 1 */
#define PB_MAXP (PB_MAXF * 4u)
#ifndef PB_N
#define PB_N 1024u                                       /* the ring, mono frames; a power of two (23 ms, 2 KB) */
#endif
#define PB_TARGET 512u                                   /* the fill a render starts with (11.6 ms; AudioBase's 416 left
                                                          * 7 frames when blocks ran up to a block late: uac_play_test) */
#define PB_HIGH 880u                                     /* over this the reader was held up: back to PB_TARGET */
#define PB_K 2                                           /* the step: PB_STEP0 + PB_K * (fill - PB_TARGET), Q16 */
#define PB_QUIET 6u                                      /* TIMER5 ticks (3 ms) without a packet: the host has stopped */
#define PB_SETTLE 100u                                   /* packets (100 ms) in a row before a stream is heard: a phone that
                                                          * wakes opens and closes it a few times, each one a click */
#define PB_STEP0 65469                                   /* 44,100 / 44,145 */
_Static_assert(PB_TARGET > UA_HALF + 2u * PB_MAXF && PB_HIGH + 3u * PB_MAXF < PB_N, "the ring holds a render and the packets around it");
#ifndef PB_POOL
#define PB_POOL                                          /* (main.c: the pool; the tests: anywhere) */
#endif
static int16_t pb_ring[PB_N] PB_POOL;
static uint8_t pbrx[PB_MAXP + 4] __attribute__((aligned(4)));   /* the EP3 OUT packet */
static volatile uint32_t pb_w, pb_r;                     /* writer: TIMER5 (pb_w); reader: the audio ISR (pb_r) */
static struct {
    volatile uint8_t alt;        /* the streaming interface's setting: 1 = the host plays */
    volatile uint8_t want;       /* AUDIO IN is chosen (usb_play_enable) */
    volatile uint8_t on;         /* EP3 is read: alt and want (TIMER5 sets it) */
    uint8_t pend;                /* a packet waits on EP3 */
    uint8_t play;                /* the reader is primed */
    volatile uint8_t quiet;      /* ticks since the last packet, to PB_QUIET */
    volatile uint8_t run;        /* packets in a row, to PB_SETTLE */
    uint16_t fade;               /* > 0: the stream has stopped, this render's first `fade` samples end it */
    int16_t y[4];                /* the reader's frames: it is between [1] and [2] */
    uint32_t frac;               /* ... this far, Q16 */
    int32_t fill_q8;             /* the fill when a render starts, smoothed */
    int32_t step;                /* this render's step, Q16 ring frames per output frame */
    uint32_t starts, pkts, drops, ovr, dry, skips;   /* streams; packets; ring full; RXCSR1 overrun; dry; held up */
} pb;
#endif

static struct {
    uint8_t up, config, pend_addr, has_pend_addr, e0_tx, e0_zlp;
    const uint8_t *e0_src;
    uint16_t e0_left;
    uint32_t resets, setups, rx_pkts, tx_pkts, sof_seen, timeouts, no_sof;
    uint32_t suspends, max_gap, retries, frame_stalls;
    uint16_t frame, frame_same;  /* last SOF frame number and how long it has not moved (x 10 ms) */
    uint8_t detached;            /* usb_detach() was called: no retry */
    volatile uint8_t suspended;  /* bus idle > 3 ms (unplugged or host asleep): the UI hides "USB" */
    uint8_t last_setup[8];
    uint8_t sysex[16];
    uint8_t sx_len, sx_on;
    volatile uint8_t uboot_req;
    volatile uint8_t ota_req;    /* F0 22 24 35 7F F7: M-UPGRADE upgrade command (FELUCCA_OTA) */
} usb;

#if FELUCCA_OTA
/* M-UPGRADE SysEx (ota.c): one received frame at a time (7-bit bytes between
 * F0 and F7; frames arriving while one is pending are dropped, the host
 * retries), and a TX ring of SysEx event packets sent before any MIDI. */
static uint8_t sx_frame[640];
static uint32_t sx_pos;
static volatile uint32_t sx_frame_len;
static volatile uint8_t sx_ready, sx_collect, sx_busy;
#define SXQ 128u                                  /* a whole announce.c SAY (~85 packets) fits (the screen reader) */
static uint32_t sx_out_q[SXQ];
static volatile uint32_t so_w, so_r;
#endif

/* MIDI rings: 4-byte USB-MIDI event packets */
#define MQ 64u
#ifndef MQ_NOW_US
#define MQ_NOW_US() 0u                                /* the device's main.c gives the time (the host tests none) */
#endif
static uint32_t midi_in_q[MQ], midi_out_q[MQ];
static uint32_t midi_in_t[MQ];                        /* when each came in, us (v0.3: the MIDI clock's pulses) */
static volatile uint32_t mi_w, mi_r, mo_w, mo_r;

static void midi_out_event(uint32_t pkt)            /* from the audio ISR */
{
    if (usb.config && mo_w - mo_r < MQ) {
        midi_out_q[mo_w % MQ] = pkt;
        RING_PUBLISH();
        mo_w++;
    }
}

/* ------------------------------------------------------- descriptors --- */
/* interfaces: 0 audio control, 1 MIDI streaming, 2 audio streaming (FELUCCA_UAC), then CDC's two.
 * With FW_USB_PLAY: 0 audio control, 1 the playback stream, 2 the recording, 3 MIDI. MIDI last: macOS 13 to 15 show no
 * audio at all from a device whose MIDI interface is numbered between audio control and the audio streams.
 * bcdDevice: 3.00 MIDI, +0.01 CDC, +0.10 the audio input, +0.44 the audio output (hosts cache descriptors per version) */
#define CDC_IF (2 + FELUCCA_UAC)
#define PLAY_IF 1u
#define UAC_AS_IF 2u                                     /* the recording, either way */
#define MIDI_IF (FW_USB_PLAY ? 3u : 1u)
#define CFG_LEN (101 + 74 * FELUCCA_CDC + 74 * FELUCCA_UAC + 74 * FW_USB_PLAY)
#define USB_NIF (2 + FELUCCA_UAC + 2 * FELUCCA_CDC + FW_USB_PLAY)
#define MIDI_STREAMING                   \
    9, 4, MIDI_IF, 0, 2, 1, 3, 0, 0,     \
    7, 0x24, 1, 0x00, 0x01, 0x41, 0x00,  \
    6, 0x24, 2, 1, 1, 0,                 \
    6, 0x24, 2, 2, 2, 0,                 \
    9, 0x24, 3, 1, 3, 1, 2, 1, 0,        \
    9, 0x24, 3, 2, 4, 1, 1, 1, 0,        \
    9, 5, 0x01, 2, 64, 0, 0, 0, 0,       \
    5, 0x25, 1, 1, 1,                    \
    9, 5, 0x81, 2, 64, 0, 0, 0, 0,       \
    5, 0x25, 1, 1, 3,
#if FELUCCA_CDC
static const uint8_t DEV_DESC[18] = {18, 1, 0x00, 0x02, 0xEF, 0x02, 0x01, 64, 0x09, 0x12, 0x01, 0x00,
                                     0x01 + 0x10 * FELUCCA_UAC, 0x03, 1, 2, 0, 1};   /* misc/IAD */
static const uint8_t CFG_DESC[] = {
    9, 2, CFG_LEN & 0xFF, CFG_LEN >> 8, USB_NIF, 1, 0, 0x80, 50,
    8, 0x0B, 0, 2 + FELUCCA_UAC, 1, 1, 0, 0,            /* IAD: audio + MIDI (IF 0-1, 0-2) */
#else
#ifndef FELUCCA_USB_PID
#define FELUCCA_USB_PID 0x0001   /* the update loader is 0x0002 */
#endif
static const uint8_t DEV_DESC[18] = {18, 1, 0x10, 0x01, 0, 0, 0, 64, 0x09, 0x12, FELUCCA_USB_PID & 0xFF,
                                     FELUCCA_USB_PID >> 8, 0x00 + 0x10 * FELUCCA_UAC + 0x44 * FW_USB_PLAY, 0x03,
                                     1, 2, 0, 1};
static const uint8_t CFG_DESC[] = {
    9, 2, CFG_LEN & 0xFF, CFG_LEN >> 8, USB_NIF, 1, 0, 0x80, 50,
#endif
    9, 4, 0, 0, 0, 1, 1, 0, 0,
#if FW_USB_PLAY
    11, 0x24, 1, 0x00, 0x01, 53, 0, 3, PLAY_IF, UAC_AS_IF, MIDI_IF,   /* AC header 1.00: both audio streams, then MIDI */
    12, 0x24, 2, 1, 0x01, 0x01, 0, 2, 0x03, 0x00, 0, 0, /* input terminal 1: USB streaming, 2 ch (L R) */
    9, 0x24, 3, 2, 0x01, 0x03, 0, 1, 0,                 /* output terminal 2: speaker, from 1 */
    12, 0x24, 2, 3, 0x03, 0x06, 0, 2, 0x03, 0x00, 0, 0, /* input terminal 3: line, 2 ch (L R) */
    9, 0x24, 3, 4, 0x01, 0x01, 0, 3, 0,                 /* output terminal 4: USB streaming, from 3 */
#elif FELUCCA_UAC
    10, 0x24, 1, 0x00, 0x01, 31, 0, 2, 1, UAC_AS_IF,    /* AC header 1.00: MIDI + audio streaming */
    12, 0x24, 2, 1, 0x03, 0x06, 0, 2, 0x03, 0x00, 0, 0, /* input terminal 1: line, 2 ch (L R) */
    9, 0x24, 3, 2, 0x01, 0x01, 0, 1, 0,                 /* output terminal 2: USB streaming, from 1 */
#else
    9, 0x24, 1, 0x00, 0x01, 9, 0, 1, 1,
#endif
#if !FW_USB_PLAY
    MIDI_STREAMING
#endif
#if FW_USB_PLAY
    9, 4, PLAY_IF, 0, 0, 1, 2, 0, 0,                    /* IF1 audio streaming (playback), alt 0: no bandwidth */
    9, 4, PLAY_IF, 1, 1, 1, 2, 0, 0,                    /* alt 1: the stream */
    7, 0x24, 1, 1, 1, 0x01, 0x00,                       /* AS general: terminal 1, delay 1, PCM */
    11, 0x24, 2, 1, 2, 2, 16, 1, PB_RATE & 0xFF, (PB_RATE >> 8) & 0xFF, PB_RATE >> 16,
                                                        /* type I: 2 ch, 16 bit, 44.1 kHz only */
    9, 5, 0x03, 0x09, PB_MAXP & 0xFF, PB_MAXP >> 8, 1, 0, 0,   /* EP3 OUT isochronous adaptive, 1 ms */
    7, 0x25, 1, 0x00, 0, 0, 0,                          /* CS endpoint: one rate, no controls */
#endif
#if FELUCCA_UAC
    9, 4, UAC_AS_IF, 0, 0, 1, 2, 0, 0,                  /* audio streaming (recording), alt 0: no bandwidth */
    9, 4, UAC_AS_IF, 1, 1, 1, 2, 0, 0,                  /* alt 1: the stream */
    7, 0x24, 1, FW_USB_PLAY ? 4 : 2, 1, 0x01, 0x00,     /* AS general: terminal 2 (4), delay 1, PCM */
    11, 0x24, 2, 1, 2, 2, 16, 1, UAC_RATE & 0xFF, (UAC_RATE >> 8) & 0xFF, UAC_RATE >> 16,
                                                        /* type I: 2 ch, 16 bit, one rate */
    9, 5, 0x84, 0x05, UAC_MAXP & 0xFF, UAC_MAXP >> 8, 1, 0, 0,   /* EP4 IN isochronous async, 1 ms */
    7, 0x25, 1, 0x01, 0, 0, 0,                          /* CS endpoint: sampling frequency control */
#endif
#if FW_USB_PLAY
    MIDI_STREAMING
#endif
#if FELUCCA_CDC
    8, 0x0B, CDC_IF, 2, 2, 2, 1, 0,                     /* IAD: CDC ACM (IF 2-3, 3-4) */
    9, 4, CDC_IF, 0, 1, 2, 2, 1, 0,                     /* communication */
    5, 0x24, 0x00, 0x10, 0x01,                          /* header 1.10 */
    5, 0x24, 0x01, 0x00, CDC_IF + 1,                    /* call management: the data IF */
    4, 0x24, 0x02, 0x02,                                /* ACM: line coding + state */
    5, 0x24, 0x06, CDC_IF, CDC_IF + 1,                  /* union */
    7, 5, 0x82, 3, 8, 0, 16,                            /* EP2 IN interrupt (never sent) */
    9, 4, CDC_IF + 1, 0, 2, 0x0A, 0, 0, 0,              /* data */
    7, 5, 0x03, 2, 64, 0, 0,                            /* EP3 OUT bulk */
    7, 5, 0x83, 2, 64, 0, 0,                            /* EP3 IN bulk */
#endif
};
typedef char cfg_len_ok[sizeof CFG_DESC == CFG_LEN ? 1 : -1];
static const uint8_t STR0[4] = {4, 3, 0x09, 0x04};
#ifdef FELUCCA_LOADER
static const uint8_t STR1[] = {42, 3, 'H', 0, 0xFC, 0, 'g', 0, 'e', 0, 'l', 0, 't', 0, 'o', 0, 'n', 0, ' ', 0, 'I', 0,
                               'n', 0, 's', 0, 't', 0, 'r', 0, 'u', 0, 'm', 0, 'e', 0, 'n', 0, 't', 0, 's', 0};
#else
static const uint8_t STR1[] = {28, 3, 'N', 0, 'i', 0, 'a', 0, 'g', 0, 'a', 0, 'r', 0, 'a', 0, ' ', 0, 'D', 0, 'r', 0, 'i', 0, 'f', 0, 't', 0};   /* manufacturer */
#endif
#ifdef FELUCCA_LOADER
static const uint8_t STR2[] = {30, 3, 'F', 0, 'e', 0, 'l', 0, 'u', 0, 'c', 0, 'c', 0, 'a', 0, ' ', 0, 'U', 0, 'p', 0,
                               'd', 0, 'a', 0, 't', 0, 'e', 0};
#else
static const uint8_t STR2[] = {38, 3, 'N', 0, 'i', 0, 'a', 0, 'g', 0, 'a', 0, 'r', 0, 'a', 0, ' ', 0, 'D', 0, 'r', 0, 'i', 0, 'f', 0, 't', 0, ' ', 0, 'F', 0, 'M', 0, '-', 0, '1', 0};   /* product (installers look for "FM-1") */
#endif

static int get_desc(uint32_t wvalue, const uint8_t **d, uint16_t *l)
{
    switch (wvalue >> 8) {
    case 1:
        *d = DEV_DESC;
        *l = sizeof DEV_DESC;
        return 1;
    case 2:
        *d = CFG_DESC;
        *l = sizeof CFG_DESC;
        return 1;
    case 3:
        switch (wvalue & 0xFFu) {
        case 0:
            *d = STR0;
            *l = sizeof STR0;
            return 1;
        case 1:
            *d = STR1;
            *l = sizeof STR1;
            return 1;
        case 2:
            *d = STR2;
            *l = sizeof STR2;
            return 1;
        default:
            return 0;
        }
    default:
        return 0;
    }
}

/* ---------------------------------------------------------- the SIE --- */
static void sie_wr(uint32_t r, uint32_t v)
{
    uint32_t n = 20000;
    if (!fm1_usb_sie_on())
        return;
    fm1_usb_sie_wr_start(r, v);
    while (!fm1_usb_sie_done() && --n)
        ;
    if (n)
        usb.timeouts = 0;                               /* consecutive failures only */
    else if (++usb.timeouts > 50u)
        usb.up = 0;                                     /* SIE dead (no clock?): stop polling it */
}

static uint32_t sie_rd(uint32_t r)
{
    uint32_t n = 20000;
    if (!fm1_usb_sie_on())
        return 0;
    fm1_usb_sie_rd_start(r);
    while (!fm1_usb_sie_done())
        if (!--n) {
            if (++usb.timeouts > 50u)
                usb.up = 0;
            return 0;
        }
    usb.timeouts = 0;
    return fm1_usb_sie_data();
}

#if FELUCCA_UAC
static void uac_ep4_reset(void)                         /* drop a queued packet; isochronous mode */
{
    sie_wr(S_INDEX, 4);
    sie_wr(S_TXCSR1, 0x48);                             /* ClrDataTog + FlushFIFO (SDK usb_g_ep_config) */
    sie_wr(S_TXCSR2, 0);
    sie_wr(S_TXCSR1, 0);
    sie_wr(S_TXCSR2, 0x40);                             /* ISO */
}

static void uac_stream(uint32_t alt)                    /* SET_INTERFACE, configuration, bus reset */
{
    uac.go = 0;                                         /* the next render primes the ring again */
    uac.flowing = 0;                                    /* ... once the host has taken a packet */
    uac.queued = 0;
    uac.wait = 0;
    RING_PUBLISH();
    uac.alt = (uint8_t)alt;
    uac.acc = 0;
    uac.last = 0;
    if (alt) {                                          /* (the fill range of the last stream stays readable) */
        uac.starts++;
        uac.fill_lo = 0xFFFFFFFFu;
        uac.fill_hi = 0;
    }
}
#endif

#if FW_USB_PLAY
/* TIMER5: EP3 is read while the host streams (alt 1) and the app wants the audio. Turned on (or `again`: a new
 * SET_INTERFACE), the endpoint starts empty and isochronous, and the reader starts over; off, its packets are left
 * where they land (the next one overruns the last: no code runs for them). */
static void usb_play_gate(int again)
{
    const uint8_t on = (uint8_t)(pb.alt && pb.want);
    if (on == pb.on && !again)
        return;
    pb.pend = 0;
    pb.run = 0;                                         /* (what the ring still has is faded out: usb_play_begin) */
    pb.quiet = PB_QUIET;
    RING_PUBLISH();
    pb.on = on;
    if (on) {
        pb.starts++;
        sie_wr(S_INDEX, 3);
        sie_wr(S_RXMAXP, PB_MAXP);
        sie_wr(S_RXCSR1, 0x90);                         /* ClrDataTog + FlushFIFO (as EP1's RX) */
        sie_wr(S_RXCSR2, 0x40);                         /* ISO */
    }
    sie_wr(S_INTRRX1E, usb.config == 1u ? (on ? 0x0Au : 0x02u) : 0u);   /* EP1 RX, + EP3 RX */
}

static void usb_play_stream(uint32_t alt)               /* SET_INTERFACE, configuration, bus reset */
{
    pb.alt = (uint8_t)(alt && usb.config == 1u);
    usb_play_gate(1);
}
#endif

static void ep1_config(void)
{
    fm1_usb_ep_txbuf(1, ep1tx);
    fm1_usb_ep_rxbuf(1, ep1rx);
    sie_wr(S_INDEX, 1);
    sie_wr(S_TXMAXP, 0xFF);
    sie_wr(S_TXCSR1, 0x48);
    sie_wr(S_TXCSR2, 0);
    sie_wr(S_RXMAXP, 0xFF);
    sie_wr(S_RXCSR1, 0x90);
    sie_wr(S_RXCSR2, 0);
    sie_wr(S_INTRRX1E, 0x02);
    fm1_usb_ep_enable(1u << 1);
#if FELUCCA_CDC
    fm1_usb_ep_txbuf(2, ep2tx);
    sie_wr(S_INDEX, 2);
    sie_wr(S_TXMAXP, 0xFF);
    sie_wr(S_TXCSR1, 0x48);
    sie_wr(S_TXCSR2, 0);
    fm1_usb_ep_txbuf(3, ep3tx);
    fm1_usb_ep_rxbuf(3, ep3rx);
    sie_wr(S_INDEX, 3);
    sie_wr(S_TXMAXP, 0xFF);
    sie_wr(S_TXCSR1, 0x48);
    sie_wr(S_TXCSR2, 0);
    sie_wr(S_RXMAXP, 0xFF);
    sie_wr(S_RXCSR1, 0x90);
    sie_wr(S_RXCSR2, 0);
    sie_wr(S_INTRRX1E, 0x0A);
    fm1_usb_ep_enable((1u << 2) | (1u << 3));
    cdc.rx_pend = 1;                                    /* look once: a packet may already wait */
#endif
#if FELUCCA_UAC
    fm1_usb_ep4_txbuf(ep4tx[0]);
    sie_wr(S_INDEX, 4);
    sie_wr(S_TXMAXP, 0xFF);
    uac_ep4_reset();
    fm1_usb_ep_enable(1u << 4);
    uac_stream(0);
#endif
#if FW_USB_PLAY
    fm1_usb_ep_rxbuf(3, pbrx);
    fm1_usb_ep_enable(1u << 3);
    usb_play_stream(0);
#endif
}

static void e0_chunk(void)
{
    uint32_t n = usb.e0_left > 64u ? 64u : usb.e0_left, i;
    int last;
    for (i = 0; i < n; i++)
        ep0buf[i] = usb.e0_src[i];
    fm1_usb_ep0_send(ep0buf, n);
    usb.e0_src += n;
    usb.e0_left = (uint16_t)(usb.e0_left - n);
    last = usb.e0_left == 0 && !(n == 64u && usb.e0_zlp);
    if (usb.e0_left == 0 && n == 64u)
        usb.e0_zlp = 0;
    sie_wr(S_INDEX, 0);
    sie_wr(S_CSR0, last ? 0x0A : 0x02);
    if (last)
        usb.e0_tx = 0;
}

static void e0_send(const uint8_t *p, uint16_t len, uint16_t wlen)
{
    if (len > wlen)
        len = wlen;
    usb.e0_src = p;
    usb.e0_left = len;
    usb.e0_zlp = (len < wlen) && (len % 64u == 0);
    usb.e0_tx = 1;
    sie_wr(S_INDEX, 0);
    sie_wr(S_CSR0, 0x40);
    e0_chunk();
}

static void ep0_service(void)
{
    static const uint8_t zero2[2];
    uint32_t csr, i;
    uint16_t wvalue, wlength;
    uint8_t *s = usb.last_setup;
    if (usb.has_pend_addr) {
        sie_wr(S_FADDR, usb.pend_addr);
        usb.has_pend_addr = 0;
    }
    sie_wr(S_INDEX, 0);
    csr = sie_rd(S_CSR0);
    if (csr & 0x04u) {                                  /* SentStall */
        sie_wr(S_CSR0, 0);
        usb.e0_tx = 0;
#if FELUCCA_CDC
        cdc.e0_rx = 0;
#endif
#if FELUCCA_UAC
        uac.e0_rx = 0;
#endif
        return;
    }
    if (csr & 0x10u) {                                  /* SetupEnd: the host abandoned the transfer */
        sie_wr(S_CSR0, 0x80);
        usb.e0_tx = 0;
#if FELUCCA_CDC
        cdc.e0_rx = 0;                                  /* else the next SETUP is taken as line coding */
#endif
#if FELUCCA_UAC
        uac.e0_rx = 0;
#endif
    }
    if (usb.e0_tx) {
        if (!(csr & 0x02u))
            e0_chunk();
        return;
    }
    if (!(csr & 0x01u))
        return;
    fm1_usb_rx_sync();
#if FELUCCA_CDC
    if (cdc.e0_rx) {                                    /* SET_LINE_CODING data stage */
        uint32_t n = sie_rd(S_COUNT0);
        for (i = 0; i < 7u && i < n; i++)
            cdc.line[i] = ep0buf[i];
        cdc.e0_rx = 0;
        goto ack;
    }
#endif
#if FELUCCA_UAC
    if (uac.e0_rx) {                                    /* SET_CUR sampling frequency: 44100 is all we */
        uac.e0_rx = 0;                                  /* have, whatever the host asks for */
        goto ack;
    }
#endif
    for (i = 0; i < 8u; i++)
        s[i] = ep0buf[i];
    usb.setups++;
    wvalue = (uint16_t)(s[2] | s[3] << 8);
    wlength = (uint16_t)(s[6] | s[7] << 8);
    switch ((uint32_t)s[0] << 8 | s[1]) {
    case 0x0005:                                        /* SET_ADDRESS */
        usb.pend_addr = s[2] & 0x7Fu;
        usb.has_pend_addr = 1;
        goto ack;
    case 0x8006: {                                      /* GET_DESCRIPTOR */
        const uint8_t *d;
        uint16_t l;
        if (get_desc(wvalue, &d, &l)) {
            if (!wlength)
                goto ack;
            e0_send(d, l, wlength);
            return;
        }
        goto stall;
    }
    case 0x0009:                                        /* SET_CONFIGURATION: 0 or 1 only */
        if (s[2] > 1u)
            goto stall;
        usb.config = s[2];
        if (usb.config == 1u)
            ep1_config();
        else
            sie_wr(S_INTRRX1E, 0);
#if FELUCCA_UAC
        if (usb.config != 1u)
            uac_stream(0);
#endif
#if FW_USB_PLAY
        if (usb.config != 1u)
            usb_play_stream(0);
#endif
        goto ack;
    case 0x8008:
        e0_send(&usb.config, 1, wlength);
        return;
    case 0x8000:
    case 0x8100:
    case 0x8200:
        e0_send(zero2, 2, wlength);
        return;
    case 0x010B:                                        /* SET_INTERFACE: alt 0 (alt 1 for the audio stream) */
#if FELUCCA_UAC
        if (s[4] == UAC_AS_IF && wvalue <= 1u && usb.config) {
            uac_ep4_reset();
            uac_stream(wvalue);
            goto ack;
        }
#endif
#if FW_USB_PLAY
        if (s[4] == PLAY_IF && wvalue <= 1u && usb.config) {
            usb_play_stream(wvalue);
            goto ack;
        }
#endif
        if (wvalue == 0)
            goto ack;
        goto stall;
    case 0x810A:
#if FELUCCA_UAC
        if (s[4] == UAC_AS_IF) {
            static uint8_t alt;
            alt = uac.alt;
            e0_send(&alt, 1, wlength);
            return;
        }
#endif
#if FW_USB_PLAY
        if (s[4] == PLAY_IF) {
            static uint8_t alt;
            alt = pb.alt;
            e0_send(&alt, 1, wlength);
            return;
        }
#endif
        e0_send(zero2, 1, wlength);
        return;
    case 0x0201: {                                      /* CLEAR_FEATURE(ENDPOINT_HALT): data toggle reset */
#if FELUCCA_CDC
        uint32_t ep = s[4] & 0x0Fu, last = 3u;
#else
        uint32_t ep = s[4] & 0x0Fu, last = 1u;
#endif
#if FELUCCA_UAC
        if (wvalue == 0 && s[4] == 0x84u)
            goto ack;                                   /* isochronous: no halt, no toggle */
#endif
#if FW_USB_PLAY
        if (wvalue == 0 && s[4] == 0x03u)
            goto ack;
#endif
        if (wvalue != 0 || ep > last)
            goto stall;                                 /* not an endpoint we have */
        if (ep) {                                       /* (EP0 has no halt to clear) */
            sie_wr(S_INDEX, ep);
            if (s[4] & 0x80u)
                sie_wr(S_TXCSR1, 0x40);
            else
                sie_wr(S_RXCSR1, 0x80);
        }
        goto ack;
    }
#if FELUCCA_CDC
    case 0x2120:                                        /* SET_LINE_CODING: 7 bytes follow */
        if (wlength) {
            cdc.e0_rx = 1;
            sie_wr(S_INDEX, 0);
            sie_wr(S_CSR0, 0x40);                       /* ServicedRxPktRdy, no DataEnd yet */
            return;
        }
        goto ack;
    case 0xA121:                                        /* GET_LINE_CODING */
        e0_send(cdc.line, 7, wlength);
        return;
    case 0x2122:                                        /* SET_CONTROL_LINE_STATE */
        cdc.dtr = s[2] & 1u;
        goto ack;
    case 0x2123:                                        /* SEND_BREAK */
        goto ack;
#endif
#if FELUCCA_UAC
    case 0x2201:                                        /* SET_CUR, endpoint: sampling frequency */
        if (s[4] != 0x84u || s[3] != 1u)
            goto stall;
        if (wlength) {
            uac.e0_rx = 1;
            sie_wr(S_INDEX, 0);
            sie_wr(S_CSR0, 0x40);                       /* the 3 bytes follow */
            return;
        }
        goto ack;
    case 0xA281:                                        /* GET_CUR / MIN / MAX: the one rate */
    case 0xA282:
    case 0xA283: {
        static const uint8_t RATE[3] = {UAC_RATE & 0xFF, (UAC_RATE >> 8) & 0xFF, UAC_RATE >> 16};
        if (s[4] != 0x84u || s[3] != 1u)
            goto stall;
        e0_send(RATE, 3, wlength);
        return;
    }
#endif
    default:
        goto stall;
    }
ack:
    sie_wr(S_INDEX, 0);
    sie_wr(S_CSR0, 0x48);
    return;
stall:
    sie_wr(S_INDEX, 0);
    sie_wr(S_CSR0, 0x60);
}

/* SysEx assembly: only short commands matter here */
static void sysex_byte(uint8_t b)
{
    static const uint8_t UBOOT_KEY[6] = {0xF0, 0x22, 0x24, 0x35, 0x7D, 0xF7};
    if (b == 0xF0) {
        usb.sx_on = 1;
        usb.sx_len = 0;
#if FELUCCA_OTA
        sx_collect = !sx_ready;
        sx_pos = 0;
#endif
    }
    if (!usb.sx_on)
        return;
#if FELUCCA_OTA
    if (sx_collect && b != 0xF0 && b != 0xF7) {
        if (sx_pos < sizeof sx_frame)
            sx_frame[sx_pos++] = b;
        else
            sx_collect = 0;                             /* too long: not ours */
    }
#endif
    if (usb.sx_len < sizeof usb.sysex)
        usb.sysex[usb.sx_len++] = b;
    if (b == 0xF7) {
        uint32_t i, ok = usb.sx_len == 6u;
        for (i = 0; ok && i < 6u; i++)
            ok = usb.sysex[i] == UBOOT_KEY[i];
        if (ok)
            usb.uboot_req = 1;
#if FELUCCA_OTA
        else if (usb.sx_len == 6u && usb.sysex[1] == 0x22 && usb.sysex[2] == 0x24 && usb.sysex[3] == 0x35 &&
                 usb.sysex[4] == 0x7F)
            usb.ota_req = 1;
        else if (sx_collect && sx_pos) {
            sx_frame_len = sx_pos;
            RING_PUBLISH();
            sx_ready = 1;                               /* main loop: ota_take() / ed_service() */
        }
        sx_collect = 0;
#endif
        usb.sx_on = 0;
    }
}

static void ep1_rx(void)
{
    uint32_t csr, n, i;
    sie_wr(S_INDEX, 1);
    csr = sie_rd(S_RXCSR1) | (sie_rd(S_RXCSR2) << 8);
    if (!(csr & 1u))
        return;
    n = sie_rd(S_RXCOUNT1) | (sie_rd(S_RXCOUNT2) << 8);
    if (n > 64u)
        n = 64u;
    fm1_usb_rx_sync();
    for (i = 0; i + 3u < n; i += 4u) {
        uint32_t cin = ep1rx[i] & 15u, pkt = (uint32_t)ep1rx[i] | (uint32_t)ep1rx[i + 1] << 8 |
                                            (uint32_t)ep1rx[i + 2] << 16 | (uint32_t)ep1rx[i + 3] << 24;
        if (cin >= 4u && cin <= 7u) {                   /* SysEx */
            uint32_t k, nb = cin == 4u || cin == 7u ? 3u : cin == 6u ? 2u : 1u;
            for (k = 0; k < nb; k++)
                sysex_byte(ep1rx[i + 1 + k]);
        } else if (((cin >= 8u && cin <= 0xEu) || (cin == 0xFu && ep1rx[i + 1] >= 0xF8u)) && mi_w - mi_r < MQ) {
            /* CIN 0xF: a single byte; the real-time ones (clock, start, continue, stop) matter */
            midi_in_q[mi_w % MQ] = pkt;
            midi_in_t[mi_w % MQ] = MQ_NOW_US();
            RING_PUBLISH();
            mi_w++;
        }
    }
    usb.rx_pkts++;
    csr = (csr & ~0x164u) | 0x10u;
    sie_wr(S_RXCSR1, csr & 0xFFu);
    sie_wr(S_RXCSR2, csr >> 8);
}

#if FELUCCA_OTA
/* ---- SysEx frames for the main loop (ota.c / editor.c hooks; felucca.c and the
 * update loader supply ota_now_ms / ota_idle) ---- */
static uint32_t ota_now_ms(void);
static void ota_idle(void);

static int ota_wire_send(const uint8_t *p, uint32_t n)   /* F0..F7 -> USB-MIDI SysEx packets */
{
    uint32_t i = 0, t0 = ota_now_ms();
    sx_busy = 1;
    while (i < n) {
        uint32_t k = n - i >= 3u ? 3u : n - i, pkt;
        uint32_t cin = k == 3u && i + 3u < n ? 4u : k == 3u ? 7u : 4u + k;   /* 4 continues; 5/6/7 end */
        pkt = cin | (uint32_t)p[i] << 8 | (k > 1u ? (uint32_t)p[i + 1] << 16 : 0u) |
              (k > 2u ? (uint32_t)p[i + 2] << 24 : 0u);
        while (so_w - so_r >= SXQ) {
            if (!*(volatile uint8_t *)&usb.config || ota_now_ms() - t0 > 200u) {
                sx_busy = 0;
                return -1;
            }
            ota_idle();
        }
        sx_out_q[so_w % SXQ] = pkt;
        RING_PUBLISH();
        so_w++;
        i += k;
    }
    sx_busy = 0;
    return 0;
}
static int ota_frame_get(const uint8_t **p, uint32_t *n)
{
    if (!sx_ready)
        return 0;
    RING_PUBLISH();                                     /* read the frame only after the flag */
    *p = sx_frame;
    *n = sx_frame_len;
    return 1;
}
static void ota_frame_done(void)
{
    RING_PUBLISH();                                     /* done with the frame before the ISR may refill it */
    sx_ready = 0;
}
#endif

static void ep1_tx(void)
{
    uint32_t csr, n = 0;
#if FELUCCA_OTA
    if (mo_w == mo_r && so_w == so_r)
        return;
#else
    if (mo_w == mo_r)
        return;
#endif
    sie_wr(S_INDEX, 1);
    csr = sie_rd(S_TXCSR1);
    if (csr & 0x01u)
        return;                                         /* previous packet still pending */
    if (csr & 0x80u)
        sie_wr(S_TXCSR1, csr & ~0x80u);
#if FELUCCA_OTA
    while (so_r != so_w && n < 64u) {                   /* SysEx first, never split by notes */
        uint32_t pkt = sx_out_q[so_r % SXQ];
        ep1tx[n] = (uint8_t)pkt;
        ep1tx[n + 1] = (uint8_t)(pkt >> 8);
        ep1tx[n + 2] = (uint8_t)(pkt >> 16);
        ep1tx[n + 3] = (uint8_t)(pkt >> 24);
        n += 4u;
        so_r++;
    }
    while (!sx_busy && so_r == so_w && mo_r != mo_w && n < 64u) {
#else
    while (mo_r != mo_w && n < 64u) {
#endif
        uint32_t pkt;
        RING_PUBLISH();                                 /* the audio ISR (producer) can preempt us: */
        pkt = midi_out_q[mo_r % MQ];                    /* slot read strictly between the index checks */
        ep1tx[n] = (uint8_t)pkt;
        ep1tx[n + 1] = (uint8_t)(pkt >> 8);
        ep1tx[n + 2] = (uint8_t)(pkt >> 16);
        ep1tx[n + 3] = (uint8_t)(pkt >> 24);
        n += 4u;
        RING_PUBLISH();
        mo_r++;
    }
    if (!n)
        return;
    fm1_usb_ep_send(1, ep1tx, n);
    sie_wr(S_TXCSR1, sie_rd(S_TXCSR1) | 0x01u);
    usb.tx_pkts++;
}

#if FELUCCA_CDC
static void ep3_rx(void)                                /* leaves the packet (NAK) while the ring is full */
{
    uint32_t csr, n, i;
    sie_wr(S_INDEX, 3);
    csr = sie_rd(S_RXCSR1) | (sie_rd(S_RXCSR2) << 8);
    if (!(csr & 1u)) {
        cdc.rx_pend = 0;
        return;
    }
    n = sie_rd(S_RXCOUNT1) | (sie_rd(S_RXCOUNT2) << 8);
    if (n > 64u)
        n = 64u;
    if (CI_N - (ci_w - ci_r) < n)
        return;                                         /* rx_pend stays: retried next poll */
    cdc.rx_pend = 0;
    fm1_usb_rx_sync();
    for (i = 0; i < n; i++)
        cdc_in[(ci_w + i) % CI_N] = ep3rx[i];
    RING_PUBLISH();
    ci_w += n;
    cdc.rx_pkts++;
    csr = (csr & ~0x164u) | 0x10u;
    sie_wr(S_RXCSR1, csr & 0xFFu);
    sie_wr(S_RXCSR2, csr >> 8);
}

static void ep3_tx(void)                                /* <= 63 bytes per packet: never needs a ZLP */
{
    uint32_t csr, n = 0;
    if (co_w == co_r)
        return;
    sie_wr(S_INDEX, 3);
    csr = sie_rd(S_TXCSR1);
    if (csr & 0x01u)
        return;
    if (csr & 0x80u)
        sie_wr(S_TXCSR1, csr & ~0x80u);
    while (co_r != co_w && n < 63u)
        ep3tx[n++] = cdc_out[co_r++ % CO_N];
    fm1_usb_ep_send(3, ep3tx, n);
    sie_wr(S_TXCSR1, sie_rd(S_TXCSR1) | 0x01u);
    cdc.tx_pkts++;
}
#endif

#if FELUCCA_UAC
/* ---- the audio input: audio.c produces (render start, then each block), TIMER5 consumes ---- */
static __attribute__((noinline)) void uac_render_start(void)   /* audio ISR, before a half buffer renders */
{
    uac.feed = uac.alt && usb.config && uac.flowing;
    if (!uac.feed) {
        uac.go = 0;                                     /* not read (yet / any more): prime when it is */
        return;
    }
    if (!uac.go) {                                      /* (re)start: silence ahead, then this render */
        uint32_t r = ua_r, i;
        for (i = 0; i < UA_PRIME; i++)
            ua_ring[(r + i) & (UA_N - 1u)] = 0;
        RING_PUBLISH();
        ua_w = r + UA_PRIME;
        uac.win_min = 0xFFFFFFFFu;
        uac.win_n = 0;
        uac.rs_trim = 1.0e-3f;                          /* X0X's I2S: ~44,145 Hz (measured) */
        uac.rs_step = 1.0f + uac.rs_trim;
        uac.rs_pos = 0.0f;
        RING_PUBLISH();
        uac.go = 1;
    }
}

/* the fill just before a block goes in: the ring's low point. Each UA_WIN, the window's lowest
 * decides whether the packets owe a few frames more (fill too high) or fewer (too low). */
static void uac_window(uint32_t fill)
{
    if (fill < uac.win_min)
        uac.win_min = fill;
    if (++uac.win_n < UA_WIN)
        return;
    uac.fill_min = uac.win_min;
    if (uac.win_min < uac.fill_lo)
        uac.fill_lo = uac.win_min;
    if (uac.win_min > uac.fill_hi)
        uac.fill_hi = uac.win_min;
    {   /* fill too high: take input faster (fewer frames out per frame in), and the other way */
        float err = (float)(int32_t)((uac.win_min > 900u ? 900u : uac.win_min) - UA_MID);
        /* a step change d moves the fill ~8,400 d frames a window: proportional 1e-5 settles in a
         * few seconds, an error of 50 frames is 0.05 % (under a cent); the trim learns the drift */
        uac.rs_trim += err * 1.0e-6f;                   /* integral: the clocks' drift */
        uac.rs_trim = uac.rs_trim > 8.0e-3f ? 8.0e-3f : uac.rs_trim < -8.0e-3f ? -8.0e-3f : uac.rs_trim;
        uac.rs_step = 1.0f + uac.rs_trim + err * 1.0e-5f;
    }
    uac.windows++;
    uac.win_min = 0xFFFFFFFFu;
    uac.win_n = 0;
}

static inline int32_t uac_s16(int32_t v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : v;
}

static void uac_frame(int32_t l, int32_t r)        /* audio ISR: one frame in, 24-bit in int32 (X0X): as many
                                                     * out as the step gives */
{
    uint32_t w = ua_w;
    float *h = uac.rs_h;
    h[0] = h[2]; h[2] = h[4]; h[4] = h[6]; h[6] = (float)(l >> 8);
    h[1] = h[3]; h[3] = h[5]; h[5] = h[7]; h[7] = (float)(r >> 8);
    while (uac.rs_pos < 1.0f) {                         /* between h[2..3] and h[4..5]: cubic Hermite */
        float t = uac.rs_pos, y[2];
        int c;
        for (c = 0; c < 2; c++) {
            float xm = h[c], x0 = h[2 + c], x1 = h[4 + c], x2 = h[6 + c];
            float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
            float c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
            y[c] = ((c3 * t + c2) * t + c1) * t + x0;
        }
        if (w - ua_r >= UA_N) {                         /* nobody reads: drop the frame */
            uac.overruns++;
            uac.rs_pos += uac.rs_step;
            continue;
        }
        ua_ring[w & (UA_N - 1u)] = (uint32_t)(uint16_t)uac_s16((int32_t)(y[0] + (y[0] >= 0.0f ? 0.5f : -0.5f))) |
                                   (uint32_t)(uint16_t)uac_s16((int32_t)(y[1] + (y[1] >= 0.0f ? 0.5f : -0.5f))) << 16;
        w++;
        uac.rs_pos += uac.rs_step;
    }
    uac.rs_pos -= 1.0f;
    RING_PUBLISH();
    ua_w = w;
}

static int uac_tap_start(void)                      /* audio ISR, a block's start: 1 if it records */
{
    if (!uac.feed)
        return 0;
    uac_window(ua_w - ua_r);
    return 1;
}

static __attribute__((noinline)) void uac_frames(const int32_t *out, uint32_t n)   /* audio ISR: a block's
                                                                                     * frames (after uac_tap_start) */
{
    uint32_t i;
    for (i = 0; i < n; i++)
        uac_frame(out[2u * i], out[2u * i + 1u]);
}

static void uac_tap(const int32_t *out, uint32_t n)  /* audio ISR: one block, 24-bit in int32 (X0X) */
{
    if (uac_tap_start())
        uac_frames(out, n);
}

/* the next packet into d: 44 / 45 frames, the 44.1 pattern, from the ring or, until it is
 * primed, silence. An empty ring repeats the last frame. Returns the frame count. */
static uint32_t uac_packet(uint32_t *d)
{
    uint32_t n = 44u, r, fill, k, i;
    uac.acc += UAC_RATE % 1000u;
    if (uac.acc >= 1000u) {
        uac.acc -= 1000u;
        n++;
    }
    if (!uac.go) {
        for (i = 0; i < n; i++)
            d[i] = 0;
        return n;
    }

    r = ua_r;
    fill = ua_w - r;

    RING_PUBLISH();                                     /* the slots after the index */
    k = fill < n ? fill : n;
    for (i = 0; i < k; i++)
        d[i] = ua_ring[(r + i) & (UA_N - 1u)];
    if (k < n) {
        uint32_t last = k ? d[k - 1u] : uac.last;
        uac.underruns++;
        for (; i < n; i++)
            d[i] = last;
    }
    uac.last = d[n - 1u];
    RING_PUBLISH();
    ua_r = r + k;
    uac.pkts++;
    uac.frames += n;
    return n;
}

/* TIMER5, 2 kHz, also nested in the render: the host takes one packet per 1 ms frame; queue the
 * next one as soon as the last has gone (TxPktRdy clear). Not paced on SOF-pending (see usb_poll).
 * The ring is fed only while the host reads: it often selects alt 1 long before its first IN token,
 * and a recorder may stop reading without going back to alt 0 (a packet waiting > 20 ms). */
static void uac_service(void)
{
    uint32_t csr, n;
    if (!usb.up || !usb.config || !uac.alt)
        return;
    sie_wr(S_INDEX, 4);
    csr = sie_rd(S_TXCSR1);
    if (csr & 0x01u) {                                  /* still queued */
        if (uac.wait < 255u && ++uac.wait == 40u && uac.flowing) {
            uac.flowing = 0;
            uac.stalls++;
        }
        return;
    }
    if (uac.queued) {
        if (csr & 0x04u)
            uac.missed++;                               /* UnderRun: an IN token found nothing queued */
        uac.flowing = 1;
    }
    uac.queued = 1;
    uac.wait = 0;
    ep4_k ^= 1u;
    n = uac_packet(ep4tx[ep4_k]);
    fm1_usb_ep4_send(ep4tx[ep4_k], n * 4u);
    sie_wr(S_TXCSR1, 0x01);                             /* TxPktRdy (and UnderRun cleared) */
}
#endif

#if FW_USB_PLAY
/* EP3 OUT: one packet (16-bit L, R, little endian) into the ring, summed to mono; dropped
 * when the ring is full */
static void usb_play_rx(void)
{
    uint32_t csr, n, i, w = pb_w;
    sie_wr(S_INDEX, 3);
    csr = sie_rd(S_RXCSR1) | (sie_rd(S_RXCSR2) << 8);
    if (!(csr & 1u)) {
        pb.pend = 0;
        return;
    }
    if (csr & 0x04u)                                    /* the packet before was not read in time */
        pb.ovr++;
    n = sie_rd(S_RXCOUNT1) | (sie_rd(S_RXCOUNT2) << 8);
    n = (n > PB_MAXP ? PB_MAXP : n) / 4u;
    fm1_usb_rx_sync();
    pb.pend = 0;
    pb.pkts++;
    pb.quiet = 0;
    if (pb.run < PB_SETTLE)
        pb.run++;
    if (PB_N - (w - pb_r) >= n) {
        for (i = 0; i < n; i++) {
            const uint8_t *q = pbrx + 4u * i;
            const int32_t l = (int16_t)(q[0] | q[1] << 8), r = (int16_t)(q[2] | q[3] << 8);
            pb_ring[(w + i) & (PB_N - 1u)] = (int16_t)((l + r) >> 1);
        }
        RING_PUBLISH();
        pb_w = w + n;
    } else {
        pb.drops++;
    }
    csr = (csr & ~0x164u) | 0x10u;
    sie_wr(S_RXCSR1, csr & 0xFFu);
    sie_wr(S_RXCSR2, csr >> 8);
}

static inline void usb_play_tick(void)                  /* TIMER5, every tick */
{
    if (pb.quiet < PB_QUIET)
        pb.quiet++;
    else
        pb.run = 0;
}

/* TIMER5 while the audio ISR runs (main_fm1.c): usb_poll waits for the render's end then, and a packet a ms comes
 * meanwhile, each over the one before. This takes the one that waits. */
static void usb_play_nested(void)
{
    if (!usb.up || !pb.on)
        return;
    usb_play_tick();
    sie_wr(S_INDEX, 3);
    if (sie_rd(S_RXCSR1) & 1u)
        usb_play_rx();
}

static void usb_play_enable(int on) { pb.want = (uint8_t)(on != 0); }   /* the main loop */

static void usb_play_prime(void)                        /* the reader: PB_TARGET frames behind the writer */
{
    uint32_t i, r = pb_w - PB_TARGET;
    for (i = 0; i < 4u; i++)
        pb.y[i] = pb_ring[r++ & (PB_N - 1u)];
    RING_PUBLISH();
    pb_r = r;
    pb.frac = 0;
    pb.fill_q8 = (int32_t)(PB_TARGET << 8);
}

/* audio ISR, before a render: 1 when this render has the host's audio (usb_play_take gives it) */
static int usb_play_begin(void)
{
    uint32_t fill;
    fill = pb_w - pb_r;
    pb.fade = 0;
    if (pb.play && (pb.quiet >= PB_QUIET || fill < 262u)) {   /* the host has stopped: out over what's left (~3 ms or more),
                                                         * not cut where the sound happens to be */
        pb.fade = (uint16_t)(fill > 264u ? 256u : fill > 24u ? fill - 8u : 16u);
        return 1;
    }
    if (!pb.play) {
        if (pb.run < PB_SETTLE || fill < PB_TARGET) {   /* not yet: only the newest is kept */
            if (fill > PB_TARGET + 2u * PB_MAXF || !pb.run)
                pb_r = pb.run ? pb_w - PB_TARGET : pb_w;
            return 0;
        }
        usb_play_prime();
        pb.play = 1;
    } else if (fill > PB_HIGH) {                        /* renders were skipped (a save, an overload) */
        pb.skips++;
        usb_play_prime();
    }
    fill = pb_w - pb_r + 4u;
    pb.fill_q8 += ((int32_t)(fill << 8) - pb.fill_q8) >> 6;
    pb.step = PB_STEP0 + PB_K * ((pb.fill_q8 - (int32_t)(PB_TARGET << 8)) >> 8);
    return 1;
}

/* Catmull-Rom between y1 and y2 at t (Q11), its coefficients doubled */
static inline int16_t pb_cubic(int32_t y0, int32_t y1, int32_t y2, int32_t y3, int32_t t)
{
    int32_t v = y3 - y0 + 3 * (y1 - y2);
    v = ((v * t) >> 11) + 2 * y0 - 5 * y1 + 4 * y2 - y3;
    v = ((v * t) >> 11) + y2 - y0;
    v = y1 + ((v * t) >> 12);
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* audio ISR: the next n mono samples at the codec's rate into d; how many there were. Fewer than n: the ring ran dry
 * (the host stopped, or its packets were lost); the reader then waits for PB_TARGET frames again */
static int usb_play_take(int16_t *d, uint32_t n)
{
    uint32_t i, r = pb_r, frac = pb.frac;
    const uint32_t w = pb_w, step = (uint32_t)pb.step;
    int32_t y0 = pb.y[0], y1 = pb.y[1], y2 = pb.y[2], y3 = pb.y[3];
    if (!pb.play)
        return 0;
    if (pb.fade && pb.fade < n)
        n = pb.fade;
    for (i = 0; i < n; i++) {
        d[i] = pb_cubic(y0, y1, y2, y3, (int32_t)(frac >> 5));       /* Q11 */
        frac += step;
        if (frac >= 65536u) {                           /* (the step stays under 2) */
            frac -= 65536u;
            if (r == w) {
                pb.dry++;
                pb.play = 0;
                return (int)i + 1;
            }
            y0 = y1;
            y1 = y2;
            y2 = y3;
            y3 = pb_ring[r++ & (PB_N - 1u)];
        }
    }
    pb.y[0] = (int16_t)y0;
    pb.y[1] = (int16_t)y1;
    pb.y[2] = (int16_t)y2;
    pb.y[3] = (int16_t)y3;
    pb.frac = frac;
    RING_PUBLISH();
    pb_r = r;
    if (pb.fade) {
        for (i = 0; i < n; i++) {                       /* 1 .. 0, rounded at both ends (Q12) */
            const int32_t x = (int32_t)(((n - 1u - i) << 12) / n), g = (((x * x) >> 12) * (3 * 4096 - 2 * x)) >> 12;
            d[i] = (int16_t)((d[i] * g) >> 12);
        }
        pb.fade = 0;
        pb.play = 0;
    }
    return (int)n;
}
#endif

static void usb_poll(void)                              /* TIMER5 ISR, 2 kHz */
{
    uint32_t iu, it, ir;
    if (!usb.up)
        return;
    if (fm1_usb_sof_take()) {                           /* SOF pending: not a reliable "host is there", */
                                                        /* it keeps firing with the cable out */
        usb.sof_seen++;
        usb.no_sof = 0;
    } else if (++usb.no_sof > usb.max_gap) {
        usb.max_gap = usb.no_sof;
    }
    if (usb.config) {                                   /* the frame number only advances with a real host */
        static uint32_t tick;
        if (++tick >= 20u) {                            /* every 20 polls = 10 ms */
            uint16_t f;
            tick = 0;
            f = (uint16_t)(sie_rd(S_FRAME1) | (sie_rd(S_FRAME2) & 7u) << 8);
            if (f != usb.frame) {
                usb.frame = f;
                usb.frame_same = 0;
                usb.suspended = 0;
            } else if (++usb.frame_same >= 10u && !usb.suspended) {   /* 100 ms frozen: unplugged / host asleep */
                usb.suspended = 1;
                usb.frame_stalls++;
            }
        }
    }
    iu = sie_rd(S_INTRUSB);
#ifdef FELUCCA_LOADER
    it = sie_rd(S_INTRTX1) | sie_rd(S_INTRTX2) << 8;    /* the update loader reads both */
    ir = sie_rd(S_INTRRX1) | sie_rd(S_INTRRX2) << 8;
#else
    it = sie_rd(S_INTRTX1);                             /* EP0..7 only: skipping INTR*2 saves */
    ir = sie_rd(S_INTRRX1);                             /* 2 SIE round trips per poll */
#endif
    if (iu & 0x01u) {                                   /* suspend: the bus went idle */
        usb.suspends++;
        usb.suspended = 1;
    }
    if (iu & 0x02u)                                     /* resume */
        usb.suspended = 0;
    if (iu & 0x04u) {                                   /* bus reset */
        usb.resets++;
        sie_wr(S_FADDR, 0);
        usb.config = 0;
        usb.suspended = 0;
        mo_r = mo_w;                                    /* nothing stale for the next host */
        usb.sx_on = 0;
#if FELUCCA_OTA
        so_r = so_w;
        sx_collect = 0;
#endif
        usb.e0_tx = 0;
        usb.has_pend_addr = 0;
#if FELUCCA_CDC
        cdc.dtr = 0;
        cdc.e0_rx = 0;
        cdc.rx_pend = 0;
#endif
#if FELUCCA_UAC
        uac.e0_rx = 0;
        uac_stream(0);
#endif
#if FW_USB_PLAY
        usb_play_stream(0);
#endif
        fm1_usb_ep0_buf(ep0buf);
        sie_wr(S_INTRUSBE, 0x07);
        sie_wr(S_INTRTX1E, 0x01);
        sie_wr(S_INTRRX1E, 0);
    }
    if (it & 0x01u)
        ep0_service();
    if (ir & 0x02u)
        ep1_rx();
    if (usb.config)
        ep1_tx();
#if FELUCCA_CDC
    if (usb.config) {
        if (ir & 0x08u)
            cdc.rx_pend = 1;
        if (cdc.rx_pend)                                /* not every poll: 3 SIE round trips each */
            ep3_rx();
        if (cdc.dtr)
            ep3_tx();
    }
#endif
#if FELUCCA_UAC
    uac_service();
#endif
#if FW_USB_PLAY
    usb_play_gate(0);                                   /* AUDIO IN chosen, or left */
    usb_play_tick();
    if (pb.on) {
        if (ir & 0x08u)
            pb.pend = 1;
        if (pb.pend)
            usb_play_rx();
    }
#endif
}

static void usb_start(void)                             /* boot, or main-loop retry while usb.up == 0 */
{
    usb.timeouts = 0;
    fm1_usb_reset();                                    /* reset whatever the ROM left */
    fm1_delay_ms(25);
    fm1_usb_attach(ep0buf);
    sie_wr(S_POWER, 0x60);
    sie_wr(S_INTRUSBE, 0x07);                           /* suspend, resume, reset (polled) */
    sie_wr(S_INTRTX1E, 0x01);
    sie_wr(S_INTRTX2E, 0);
    sie_wr(S_INTRRX1E, 0);
    sie_wr(S_INTRRX2E, 0);
    fm1_usb_ep_enable(0x1Fu);
    usb.up = usb.timeouts < 3u;                         /* a dead SIE leaves USB off */
}

/* Powered on without a cable, the SIE does not answer and usb_start leaves
 * USB off: retry once a second from the main loop so a cable plugged in
 * later still enumerates. */
static void usb_retry(uint32_t now_ms)
{
    static uint32_t t;
    if (usb.up || usb.detached || now_ms - t < 1000u)
        return;
    t = now_ms;
    usb.retries++;
    usb_start();
}

static void usb_detach(void)
{
    usb.detached = 1;
    usb.up = 0;
    fm1_usb_off();
}
