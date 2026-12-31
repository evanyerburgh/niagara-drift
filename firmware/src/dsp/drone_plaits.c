/* SPDX-License-Identifier: GPL-3.0-only */
/* THE DRONES' ENGINES (0.4; OM_PLAITS, on by default, 0 builds X-Wave alone): a Plaits engine in place of a drone's oscillator and its
 * partner, after them everything ours (the sub, noise, Character, Feedback, drive, filter, level). The engines are
 * Mutable Instruments' own code (drone_plaits.cc, C++), on the second core beside the strings.
 * WHERE IT RUNS: its own job on the second core, handed over mid-block (pl_mid, after the strings' wait: their job is
 * back) and waited for at the block's end (pl_end), so it renders while CPU0 runs the effects and never holds the
 * drones or the strings up. Each job renders what each drone will need next, into that drone's ring; render_group
 * reads only what earlier jobs finished (the ring is written after this block's drones were read). Who writes what:
 *   pl_job_in: CPU0, only in pl_after (no job is out); the job reads it
 *   pl_ring: the job writes from pl_job_in.w on; CPU0 reads the samples before it (pl_r .. + pl_fill), never the same
 *   pl_r, pl_fill, pl_x, pl_note: CPU0's
 * The host and the emulator run the job at the block's start on the same pl_job_in: the same samples.
 * Included in drone.c, before drone_strings.c. */

#include "drone_plaits.h"

/* A CHANGE CROSSFADES (Evan, 2026-11-21: a change between engines "is like a switch, it is sudden"; he picked a true
 * crossfade): ours to an engine and back on CPU0 (pl_x), one engine to another in the job (both rendered, equal power),
 * over pl_ft: 1 s from the Osc page's knob, half the Scene time from a scene (the engine flips half way: the fade ends
 * with the glide), at least 50 ms (dr_pl_fade) */
#define PL_FADE_MIN_S 0.05f
/* EACH ENGINE'S LEVEL, as loud as our oscillator (ledger 127, 2026-11-30; the loudness, A-weighted and 200 Hz
 * high-passed): at its start (PL_START in ui.c) as loud as X-Wave's saw on the same note, the filter open (Bare's drone
 * I; it was 1.5-7 dB over: the first levelling was on another sound), then made up across each of its three knobs and
 * the note it plays (below), so a turn changes the sound, not mostly its loudness. With the 16 bits' scale */
static const float PL_GAIN[PL_NENG] = {0.0f, 1.174f / PL_GMAX, 2.632f / PL_GMAX, 2.089f / PL_GMAX, 6.403f / PL_GMAX, 1.967f / PL_GMAX, 1.259f / PL_GMAX, 0.0f};
/* ... its level across Wave (its Timbre), Width (its Morph) and Harmonics (0, 10, .. 100; the start 1), each measured
 * with the other two at the start, against the start (the host, ~/niagara-drift-notes/renders/2026-11-30-engine-levels/):
 * the big swings were Formant's Timbre (17 dB under at 0) and Morph (20 under at 100), Swarm's Morph (9 under at 0),
 * the String machine's Timbre (8 under at 0); a quiet end is made up +10 dB at most (its energy where the ear hears
 * little, as the noises'), and the three together +10 at most. Additive, String machine, Analog, Swarm, Wavetable,
 * Formant */
static const float PL_LV_T[PL_AUDIO - 1][11] = {
    {0.920f, 1.117f, 1.293f, 1.091f, 1.000f, 1.275f, 1.007f, 1.084f, 1.164f, 0.847f, 0.801f},
    {2.427f, 1.654f, 1.411f, 1.216f, 1.089f, 1.000f, 1.105f, 1.149f, 1.336f, 1.503f, 1.479f},
    {1.471f, 1.553f, 1.404f, 1.011f, 0.986f, 1.000f, 1.068f, 0.896f, 0.782f, 0.763f, 0.681f},
    {0.953f, 0.910f, 1.066f, 0.886f, 1.154f, 1.000f, 1.081f, 1.049f, 1.063f, 1.096f, 1.170f},
    {0.772f, 1.191f, 1.252f, 0.870f, 0.864f, 1.000f, 1.152f, 0.889f, 0.874f, 0.853f, 0.998f},
    {3.162f, 3.162f, 3.105f, 2.095f, 1.352f, 1.000f, 0.871f, 0.793f, 0.739f, 0.726f, 0.748f},
};
static const float PL_LV_M[PL_AUDIO - 1][11] = {
    {1.508f, 1.482f, 1.398f, 1.366f, 1.000f, 0.847f, 0.662f, 0.854f, 0.859f, 0.580f, 0.800f},
    {1.185f, 1.295f, 1.330f, 1.000f, 0.786f, 0.927f, 1.038f, 1.058f, 1.100f, 0.960f, 0.875f},
    {1.091f, 1.047f, 0.989f, 0.934f, 1.001f, 1.000f, 0.933f, 0.882f, 0.785f, 0.912f, 1.382f},
    {3.162f, 2.662f, 2.124f, 1.604f, 1.248f, 1.000f, 0.792f, 0.651f, 0.625f, 0.648f, 0.644f},
    {1.134f, 1.164f, 1.146f, 0.925f, 1.035f, 1.000f, 0.913f, 1.435f, 1.070f, 0.984f, 0.527f},
    {3.162f, 1.923f, 1.405f, 1.034f, 1.033f, 1.000f, 1.051f, 1.061f, 1.436f, 3.162f, 3.162f},
};
static const float PL_LV_H[PL_AUDIO - 1][11] = {
    {1.012f, 1.077f, 1.024f, 0.883f, 0.797f, 0.812f, 0.893f, 1.000f, 1.132f, 1.256f, 1.368f},
    {1.000f, 1.030f, 1.070f, 1.079f, 1.201f, 1.185f, 1.181f, 1.188f, 1.178f, 1.274f, 1.261f},
    {1.376f, 1.322f, 1.283f, 1.234f, 1.186f, 1.000f, 0.983f, 0.938f, 0.902f, 0.870f, 0.845f},
    {1.108f, 1.022f, 1.065f, 0.962f, 1.029f, 1.000f, 0.936f, 0.881f, 0.828f, 0.888f, 0.800f},
    {1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f},   /* Wavetable: a bank each step, none */
    {2.215f, 2.170f, 2.115f, 1.953f, 1.495f, 1.000f, 1.220f, 1.366f, 1.313f, 1.255f, 1.208f},
};
/* ... and by the note it plays (MIDI 36, 48, .. 96; 1 at the drones' D3), against our saw on each note: Additive
 * and Formant thin out up high (Additive 18 dB under at 96 against its D3, made up +10 at most) */
static const float PL_LV_N[PL_AUDIO - 1][6] = {
    {0.735f, 0.943f, 1.342f, 1.888f, 3.162f, 3.162f},
    {0.959f, 0.964f, 1.198f, 1.425f, 1.710f, 2.837f},
    {1.123f, 1.031f, 0.860f, 0.815f, 0.774f, 0.746f},
    {1.016f, 0.997f, 1.016f, 1.018f, 1.012f, 1.034f},
    {0.854f, 0.982f, 1.097f, 1.189f, 1.317f, 1.407f},
    {0.667f, 0.942f, 1.349f, 1.740f, 2.220f, 2.354f},
};

/* ADDITIVE'S WAVE ON HIGH NOTES (ledger 173, the 0.4 QA): Wave (Timbre) picks the loudest of its 24 harmonics, so on
 * a high note its top half went over 10 kHz and, past the hearing, silent (C#5: Wave 75-100 all above 10 kHz; D#6
 * silent). Above the middle of the room a note has (the loudest harmonic under ~8 kHz), the rest of the turn is squeezed into it, so every part is heard and the lower half plays the harmonics it did (Evan, 2026-12-04: a squeeze of the whole knob moved Wave 25 to a lower pitch);
 * from E4 down it is as before */
static float pl_add_timbre(float t, float note)
{
    const float top = fm_clampf((18.18f * fm_exp2f((69.0f - note) * (1.0f / 12.0f)) - 1.0f) * (1.0f / 23.0f), 0.0f, 1.0f),
                k = 0.5f * top;
    return t < k ? t : k + (t - k) * (top - k) / (1.0f - k);
}

static float pl_tab11(const float *t, float x)   /* a table over 0, 10, .. 100, at x (0..1) */
{
    const float v = fm_clampf(x * 10.0f, 0.0f, 10.0f);
    const int i = (int)v < 10 ? (int)v : 9;
    return t[i] + (t[i + 1] - t[i]) * (v - (float)i);
}
static float pl_mk(int e, float timbre, float morph, float harm, float note)   /* engine e's make-up there */
{
    float m, v;
    int i;
    if (e < PL_ADDITIVE || e >= PL_AUDIO)
        return 1.0f;
    e -= PL_ADDITIVE;
    v = fm_clampf((note - 36.0f) * (1.0f / 12.0f), 0.0f, 5.0f);
    i = (int)v < 5 ? (int)v : 4;
    m = pl_tab11(PL_LV_T[e], timbre) * pl_tab11(PL_LV_M[e], morph) * pl_tab11(PL_LV_H[e], harm) *
        (PL_LV_N[e][i] + (PL_LV_N[e][i + 1] - PL_LV_N[e][i]) * (v - (float)i));
    return m < 3.162f ? m : 3.162f;
}

#define PL_NSLOT 4                          /* the job's slots: drone I's engine, drone II's, their noise sources */
static int16_t pl_ring[PL_NSLOT][PL_RING] DR_POOL;   /* each slot's samples ahead (4 KB) */
static struct {                             /* CPU0 -> the job */
    uint32_t w[PL_NSLOT], want[PL_NSLOT];   /* where to write, how many */
    pl_req_t q[PL_NSLOT];                   /* what: the engine, the one it crossfades from, the knobs */
} pl_job_in DR_POOL;
static uint32_t pl_r[PL_NSLOT], pl_fill[PL_NSLOT];   /* CPU0's: the next sample to read; how many are ready */
#define AI_GMAX 4.0f                        /* AUDIO IN's most: +12 dB, so its samples keep 14 bits at 0 dB */
static volatile float pl_plg_now;           /* this drone's, while it renders: volatile, so the loop reads it where it's
                                             * used (kept in a register it cost 478 B of the RAM code, which has 96 left) */
static float pl_plg[2] = {PL_GMAX / 32768.0f, PL_GMAX / 32768.0f};   /* each drone's ring to its sound (AUDIO IN: its own) */

/* EACH DRONE'S NOISE SOURCE (0.4; P_NZ_SRC_0 + g): Plaits' Filtered or Particle noise in place of our random numbers,
 * an engine on the second core a drone (slots 2 and 3), so the drone's Noise is still how much, its filter, LFO and
 * Swell still shape it (Evan, 2026-11-24, from renders against a separate noise voice: "I like A better"; the Noise
 * knob's second half, the drone's own sound fading out, "gives me the transition I wanted"). Tuned P_NZ_OCT octaves
 * over the drone's own note, one octave up to start (Evan, on the FM-1: "+1 octave"), gliding as a knob does. Good out of the box
 * (Evan's rule): each source starts where it sounds best, as the renders he picked it from (Filtered's wind: Clock 80,
 * Reso 40, Filter 50; Particle's rain: Density 68 (Timbre 0.75), Ring 20 (its Morph 0.6), Scatter 30), its three controls saved with
 * the sound, each drone's its own. A change crossfades: ours and an engine on CPU0 (pl_nzx1, a step a block), Filtered
 * and Particle in the job, as the drones' engines; over nz_ft, half a second from the knob, half the Scene time from a
 * scene (dr_nz_fade) */
#define NZ_GMAX 32.0f
static const float NZ_MK[2] = {1.07f * 2.61f * 0.422f, 0.89f * 17.9f * 0.589f};
/* ... and its LEVEL across the setting under the hand (Reso, Density 0, 10, .. 100; the start's in between), so a turn
 * changes the sound, not mostly its loudness (the same measure, in passes: the drones' drive bends Particle's clicks):
 * Filtered's Reso within 1 dB of our white noise all the way; Particle's Density, which moved 18 dB, within 1 dB from
 * 50 up, its rush brought down; its fewest drops (0-40) stay 3-10 dB under: their clicks already reach the drones' soft
 * clip, so more gain only roughens them. In dB: Filtered +3.8 +1.3 -0.3 -0.9 -0.7 -1.5 -2.3 -0.9 -1.6 +1.1 -1.6; Particle +7.9 +7.5 +7.3 +7.4 +6.5 +6.5 +3.9 +0 -4.3 -6.8 -10.7 */
static const float NZ_LV[2][11] = {
    {1.549f, 1.161f, 0.966f, 0.902f, 0.923f, 0.841f, 0.767f, 0.902f, 0.832f, 1.135f, 0.832f},
    {2.483f, 2.371f, 2.317f, 2.344f, 2.113f, 2.113f, 1.567f, 1.000f, 0.610f, 0.457f, 0.292f}};
static float nz_xf[2], nz_xs[2];            /* CPU0's: that crossfade at the next sample asked for, its step a sample */
static float pl_nzx1[2];                    /* CPU0's: how far each drone's source replaces ours, this block */
#if OM_PLAITS                               /* (drone.c reads it only with the engines) */
static float pl_nzw = NZ_GMAX * 65536.0f * (1.0f / (1.7320508f * 1.2083f));   /* a ring sample to our white noise's
                                             * scale (NZ_GMAX x the ring's 16 bits to white's 32, over white's level:
                                             * 2^31 / sqrt 3 x 1.208) */
#endif
static float nz_ft[2] = {0.5f, 0.5f};       /* the next change's fade, s (dr_nz_fade) */
void dr_nz_fade(int g, int ms)
{
    const float s = (float)ms * 0.001f;
    nz_ft[g & 1] = s > PL_FADE_MIN_S ? s : PL_FADE_MIN_S;
}
static uint8_t nz_thru[2];                  /* CPU0's: that drone's noise change goes through ours (the budget, below) */
/* A DRONE'S NOISE ENGINE SLEEPS AT NOISE 0 (Evan, 2026-11-30, with the quiet Presets on Filtered): its samples are
 * read only while the drone's Noise is above 0 (render_group), so with the knob and its glide both at 0 nothing is
 * made; it wakes as the knob leaves 0, before its glide is heard, and comes straight in (nz_wake: no crossfade from
 * ours, which would be heard as white noise first) */
static uint8_t nz_wake[2];                  /* CPU0's: woken, to come in at once when its first samples are there */
static uint8_t nz_slept[2];                 /* ... asleep (its Noise at 0) since it last made samples */
static int nz_quiet(int g)
{
    return par[DR_GP(g & 1, GP_NOISE)] == 0 && pfs[DR_GP(g & 1, GP_NOISE)] <= 0.0f;
}
static int nz_want(int g)                   /* drone g's source as saved, as an engine (PL_OURS: ours; asleep, ours) */
{
    const int v = par[P_NZ_SRC_0 + (g & 1)];
    return !OM_PLAITS || nz_quiet(g) ? PL_OURS
         : v == DR_NZ_FILTERED ? PL_NOISE : v == DR_NZ_PARTICLE ? PL_PARTICLE : PL_OURS;
}
static int nz_sel(int g)                    /* ... as heard: ours while a change goes through ours */
{
    return nz_thru[g & 1] ? PL_OURS : nz_want(g);
}
/* Filtered's level across its Clock and its Filter (0, 10, .. 100), measured as the noise voice (2026-11-23, Reso 40
 * and 90: the same shape), against Clock 80 and Filter 50: a slow Clock is grainy and quiet (26 dB under at 0, its
 * energy low, where the ear hears little), made up only as far as its peaks allow (+10 dB at most: the rest would pass
 * full scale); the Filter within 1 dB (it swung 4). Particle's Ring and Scatter need none: within 1.6 dB */
static const float NZ_CK[11] = {3.199f, 2.985f, 2.985f, 2.985f, 2.723f, 2.570f, 2.188f, 0.881f, 1.0f, 1.396f, 1.758f};
static const float NZ_FL[11] = {0.989f, 1.202f, 1.396f, 1.429f, 1.202f, 1.0f, 1.216f, 1.288f, 1.274f, 1.084f, 0.881f};
/* PARTICLE'S DENSITY SPREAD EVENLY (Evan, 2026-11-24, on the FM-1: it "spends too long on single drops"): Plaits'
 * Timbre sets the drops a second as 2^(12 t^2) (1.6 a second at 0); as Timbre itself the knob gave 0-40 to 1.6-6 drops
 * and 80-100 to one rush (318-6,300). Timbre^2 = 0.827 x the knob makes it even in drops a second, 1.6 at 0, ~9 at 25,
 * ~48 at 50, ~1,500 at 100 (a rush); Evan's starting sound (Timbre 0.75) is the knob's 68, its new start */
#define NZ_DENS_K (0.5625f / 0.68f)    /* the knob's 68 is Timbre 0.75 exactly */
static float nz_dens_t(float d)             /* the knob (0..100) to Particle's Timbre */
{
    return fm_sqrtf(NZ_DENS_K * fm_clampf(d, 0.0f, 100.0f) * 0.01f);
}
static float nz_tabv(const float *t, float x)   /* a table over 0, 10, .. 100, at x */
{
    const float v = fm_clampf(x * 0.1f, 0.0f, 10.0f);
    const int i = (int)v < 10 ? (int)v : 9;
    return t[i] + (t[i + 1] - t[i]) * (v - (float)i);
}
static float nz_tab(const float *t, int p)  /* a table over a knob (0, 10, .. 100), at its value as it glides */
{
    const float v = fm_clampf(pfs[p] * 0.1f, 0.0f, 10.0f);
    const int i = (int)v < 10 ? (int)v : 9;
    return t[i] + (t[i + 1] - t[i]) * (v - (float)i);
}
/* ... and its level by the note it plays (MIDI 36, 48, .. 96; Evan, 2026-11-24: on the drone's own note it sounded
 * lower and darker than the noise voice): an engine tuned low puts its energy where the ear hears little (Noise 200,
 * white the reference, the host: Filtered -15.9 -8.9 -3.5 -1.3 -1.7 -8.5 dB, Particle -21.6 -10.0 -3.2 -1.1 -0.5
 * -1.6), made up to our white noise as far as +6 dB and peaks under 0.85 allow (low, it stays darker: its sound).
 * Ledger 172 (the 0.4 QA): low, they filled the headroom (5-35 % of samples in the output's clip); now tuned no
 * lower than C3 (nz_after) and their boom under 200 Hz taken out (a high-pass in the job, drone_plaits.cc): at or over
 * our white noise above 200 Hz all along Noise 0-200, under 0.5 % clipped. Ledger 193 (the 0.4.1 QA, Evan's pick
 * 2026-12-11): Filtered on notes 48-66 (a drone up to ~F#3, the noise an octave up) still came out 6-10 dB over our
 * white-pink (A-weighted + 200 Hz high-pass) and clipped 3-8 % of samples at half MASTER (Noise 100-200); its make-up
 * at MIDI 48, 60 and 72 brought down to 0-4 dB over white-pink, <= 0.3 % clipped (the Presets with it: 0.6 dB at most) */
static const float NZ_NT[2][6] = {{1.995f, 1.0f, 0.6f, 0.85f, 1.216f, 1.995f},
                                  {1.995f, 1.884f, 1.445f, 1.135f, 1.059f, 1.202f}};
static float nz_nt(int e, float note)       /* engine e's make-up at its note */
{
    const float v = fm_clampf((note - 36.0f) * (1.0f / 12.0f), 0.0f, 5.0f);
    const int i = (int)v < 5 ? (int)v : 4, k = e == PL_PARTICLE;
    return NZ_NT[k][i] + (NZ_NT[k][i + 1] - NZ_NT[k][i]) * (v - (float)i);
}
/* PARTICLE'S RING, its level (Evan, 2026-11-24, on the FM-1: Ring "not heard"): Ring lengthens each drop's ping,
 * which with sparse drops is mostly louder (at Density 0, 16 dB from Ring 0 to 100) and with a rush barely changes
 * (within 3 dB from Density 50 up: the drops already fill the sound, so Ring is heard in the sparse half). Made up over
 * Density x Ring (0, 25, .. 100 each; the host, noise only, against Ring 20 at the same Density), so a turn of Ring
 * changes the drops' ring, not mostly their loudness */
static const float NZ_RG[5][5] = {{1.556f, 0.895f, 0.612f, 0.400f, 0.247f},
                                    {1.127f, 0.971f, 0.515f, 0.459f, 0.439f},
                                    {1.294f, 0.938f, 0.807f, 0.745f, 0.780f},
                                    {1.180f, 0.959f, 0.971f, 0.865f, 1.028f},
                                    {1.086f, 0.979f, 0.935f, 1.026f, 0.853f}};
static float nz_ring_mk(int g)              /* drone g's Particle: Ring's make-up at its Density and Ring */
{
    const float u = fm_clampf(pfs[P_NZ_DENS_0 + g] * 0.04f, 0.0f, 4.0f), w = fm_clampf(pfs[P_NZ_RING_0 + g] * 0.04f, 0.0f, 4.0f);
    const int i = (int)u < 4 ? (int)u : 3, j = (int)w < 4 ? (int)w : 3;
    const float a = u - (float)i, b = w - (float)j;
    return (NZ_RG[i][j] * (1.0f - b) + NZ_RG[i][j + 1] * b) * (1.0f - a) +
           (NZ_RG[i + 1][j] * (1.0f - b) + NZ_RG[i + 1][j + 1] * b) * a;
}
static float nz_mk(int g, int e)            /* drone g's engine e's make-up at its setting as it glides, / NZ_GMAX */
{
    const int k = e == PL_PARTICLE;
    g &= 1;
    if (e != PL_NOISE && e != PL_PARTICLE)
        return 0.0f;
    return NZ_MK[k] * (k ? nz_tabv(NZ_LV[1], 100.0f * nz_dens_t(pfs[P_NZ_DENS_0 + g])) : nz_tab(NZ_LV[0], P_NZ_RESO_0 + g)) *
           (k ? nz_ring_mk(g) : nz_tab(NZ_CK, P_NZ_CLOCK_0 + g) * nz_tab(NZ_FL, P_NZ_FILT_0 + g)) * (1.0f / NZ_GMAX);
}
/* the drone's noise send (0.4, row 30(b); Evan, 2026-11-29, picked from renders, then a send of its own, not tied to the
 * cutoff send): the cutoff send's LFO (its tap) moves Filtered's Clock and Particle's Density by the noise send's depth
 * (P_NZ_LFO_0 / 1, squared as the other depths, by Movement), so the noise can breathe with the drone's filter, against
 * it, or alone (after the filter since #146, the filter's sweep didn't reach it). A knob value 0..1 slid to fit the swing,
 * as lfo_fit; the LFO as its route left the last block (the engines read their knobs once a block). The noise's level
 * make-up stays at the knob's setting, so its dips are heard, as in the renders */
static float nz_lfo(int g, float b)
{
    const grp_t *v = &grp[g];
    const uint32_t t = BLK / CR - 1u;
    float fl = lfo_at(v->rt[1], t);
    if (v->rw[1] < 1.0f)
        fl = lfo_at(v->rp[1], t) + (fl - lfo_at(v->rp[1], t)) * v->rw[1];
    const float famt = depth_amtf(pfs[P_NZ_LFO_0 + g]) * pfs[P_MOVE] * 0.02f;
    const float o = 0.5f * fl * famt, sp = 0.5f * fm_fabsf(famt) * (v->rt[1] == DR_LFO_BOTH || v->rp[1] == DR_LFO_BOTH ? 2.0f : 1.0f);
    if (sp <= 0.5f)
        return fm_clampf(fm_clampf(b, sp, 1.0f - sp) + o, 0.0f, 1.0f);
    return fm_clampf(0.5f + o * (0.5f / sp), 0.0f, 1.0f);
}
volatile float dr_nz_clock[2], dr_nz_dens[2];   /* Filtered's Clock and Particle's Density as heard (knob units), the screen's */
static void nz_knobs(int g, int e, float *t, float *m, float *h)   /* drone g's engine e's Timbre, Morph, Harmonics */
{
    const int k = e == PL_PARTICLE;
    g &= 1;
    float dk = pfs[P_NZ_DENS_0 + g], ck = pfs[P_NZ_CLOCK_0 + g] * 0.01f;
    if (pfs[P_NZ_LFO_0 + g] != 0.0f) {      /* (else the knobs exactly, as before) */
        dk = 100.0f * nz_lfo(g, dk * 0.01f);
        ck = nz_lfo(g, ck);
    }
    dr_nz_dens[g] = dk;
    dr_nz_clock[g] = 100.0f * ck;
    *t = k ? nz_dens_t(dk) : ck;
    *m = k ? 0.5f + pfs[P_NZ_RING_0 + g] * 0.005f : pfs[P_NZ_RESO_0 + g] * 0.01f;   /* Ring: Morph 0.5 .. 1 */
    *h = (k ? pfs[P_NZ_SCAT_0 + g] : pfs[P_NZ_FILT_0 + g]) * 0.01f;
}
static float pl_x[2];                       /* CPU0's: how far Plaits replaces our oscillators, 0..1 */
static float pl_note[2];                    /* CPU0's: each drone's pitch as its oscillator heard it last (render_group) */
static float pl_xf[2], pl_xs[2];            /* CPU0's: that crossfade at the next sample asked for, its step a sample */
static float pl_wait[2];                    /* CPU0's: samples left of a change's fade while it waits its turn (0: none) */
static float pl_ft[2] = {1.0f, 1.0f};       /* the next change's fade, s (the UI's, dr_pl_fade) */
static float pl_fs[2] = {1.0f / DR_SR, 1.0f / DR_SR};   /* ... ours to an engine and back: its step a sample (render_group,
                                                       * in RAM: worked out here, not there) */

void dr_pl_fade(int g, int ms)              /* the UI, before it changes drone g's engine: over ms */
{
    const float s = (float)ms * 0.001f;
    pl_ft[g & 1] = s > PL_FADE_MIN_S ? s : PL_FADE_MIN_S;
    pl_fs[g & 1] = 1.0f / (pl_ft[g & 1] * DR_SR);
}
_Static_assert(PL_NENG == DR_NENG, "drone.h's engines are drone_plaits.h's");

/* THE SECOND CORE'S BUDGET (the CPU plan's step 2, 2026-11-24): each drone's engine and its noise engine (0.4: up to
 * four at once, the strings beside them) share the job, and a crossfade from one engine to another runs both. What each
 * costs (host instructions a sample, one slot, playing alone in it: PL_COST, 2026-11-24), and what the job may take:
 * the most it ran on the FM-1 with the strings on and no late block (2026-11-22, the engine turns: String machine to
 * Swarm beside Wavetable and a Particle noise, 452 + 320 + 383 + 262; blocks to 5.54 of 5.8 ms; the 0.4 stress test
 * sets it again). A crossfade that would take the job past it goes through ours instead (pl_thru,
 * nz_thru): the old engine fades out to our oscillator (or our white .. pink) over half the time, then the new one in
 * over the other half, so a slot never runs two engines; under it, as before */
static const uint16_t PL_ECOST[PL_NALL] = {0, 273, 377, 156, 218, 338, 173, 0, 178, 262};   /* 2026-11-28 (#147: the
                                             * unheard aux outputs skipped, JamesOS's exact speed-ups; the budget's
                                             * line unchanged, so more crossfades play both engines) */
#define PL_BUDGET 1420u
static uint8_t pl_thru[2];                  /* CPU0's: that drone's engine change goes through ours */
static uint8_t nz_last[2], nz_old[2];       /* CPU0's: each drone's noise engine playing (on while ours fades back
                                             * in); the one it crossfades from (PL_OURS: none) */
static uint8_t pl_last[2];                  /* CPU0's: the engine last chosen (it plays on while fading out) */
static uint8_t pl_old[2];                   /* CPU0's: the engine pl_last crossfades from (PL_OURS: none) */
static uint32_t pl_load(void)               /* the job as it stands: every engine it renders, crossfades' both */
{
    uint32_t c = 0;
    int g;
    for (g = 0; g < 2; g++)
        c += PL_ECOST[pl_last[g]] + PL_ECOST[pl_old[g]] + PL_ECOST[nz_last[g]] + PL_ECOST[nz_old[g]];
    return c;
}
static int pl_want(int g)                   /* drone g's engine as saved (P_PL_ENG_0 + g; PL_OURS: ours, or none built) */
{
    const int e = par[P_PL_ENG_0 + (g & 1)];
    return !OM_PLAITS || e < 0 || e >= PL_NENG ? PL_OURS : e;
}
static int pl_sel(int g)                    /* ... as heard: ours while a change goes through ours */
{
    return pl_thru[g & 1] ? PL_OURS : pl_want(g);
}

static int pl_runs(int g)                    /* drone g's engine needs the second core (AUDIO IN doesn't) */
{
    const int s = pl_sel(g);
    return (s != PL_OURS && s != PL_AUDIO) || (pl_last[g] != PL_AUDIO && pl_x[g] > 0.0f);
}
static int pl_active(void)
{
    return pl_runs(0) || pl_runs(1) || nz_sel(0) || nz_sel(1) || pl_nzx1[0] > 0.0f ||
           pl_nzx1[1] > 0.0f;
}

#if defined(PL_COST) && defined(__APPLE__)   /* the host: the job's instructions a sample, printed at exit */
#include <libproc.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static uint64_t pl_ci, pl_cn;
static uint64_t pl_instr(void)
{
    struct rusage_info_v4 ri;
    proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&ri);
    return ri.ri_instructions;
}
static uint64_t pl_cmax[9];                 /* the costliest job a block, by how many engines it ran */
static void pl_cost_report(void)
{
    int k;
    if (pl_cn)
        fprintf(stderr, "plaits job: %.0f host instr/sample (%llu samples)\n", (double)pl_ci / (double)pl_cn,
                (unsigned long long)pl_cn);
    for (k = 1; k < 9; k++)
        if (pl_cmax[k])
            fprintf(stderr, "plaits job, %d engines: at most %llu host instr\n", k, (unsigned long long)pl_cmax[k]);
}
#endif
DR_FAR_FN(void, pl_eng_render, (int, const pl_req_t *, int16_t *, uint32_t, uint32_t))   /* (in RAM: drone_plaits.cc) */
static void pl_job(void)                    /* the job's part (the second core) */
{
    int g;
#if defined(PL_COST) && defined(__APPLE__)
    static int reg;
    uint64_t i0 = pl_instr();
    if (!reg)
        reg = 1, atexit(pl_cost_report);
#endif
    for (g = 0; g < PL_NSLOT; g++) {
        const uint32_t n = pl_job_in.want[g] <= PL_RING ? pl_job_in.want[g] : PL_RING;
        if (n && pl_job_in.q[g].eng != PL_OURS)
            DR_FAR(pl_eng_render)(g, &pl_job_in.q[g], pl_ring[g], pl_job_in.w[g], n);
    }
#if defined(PL_COST) && defined(__APPLE__)
    if (pl_job_in.want[0] || pl_job_in.want[1] || pl_job_in.want[2] || pl_job_in.want[3]) {
        uint32_t w = BLK;
        const uint64_t c = pl_instr() - i0;
        int ne = 0;
        for (g = 0; g < PL_NSLOT; g++)
            if (pl_job_in.want[g] && pl_job_in.q[g].eng != PL_OURS)
                ne += 1 + (pl_job_in.q[g].old != PL_OURS);
        if (ne < 9 && c > pl_cmax[ne])
            pl_cmax[ne] = c;
        pl_ci += c;
        pl_cn += w;
    }
#endif
}

/* THE STRING MACHINE'S CHORDS ON THE TUNING (Evan, 2026-11-22, as the strings): each chord note's 12-tone step k over
 * drone g's set note moved to the Tuning's note nearest its just size (dr_tun_over, as the partner's interval); worked
 * out again only when what dr_tun_over reads changes: the sound's Tuning, this drone's set note and drone I's (a
 * moving Tuning, Just or Shruti, is built on drone I's: the review of #130 found drone II's chord left on its old root),
 * all from base[] as dr_tun_over (a gesture moving par[] changes nothing here) */
static void pl_tune(int g, float *tun)
{
    static const int16_t JUST[12] = {0, 112, 204, 316, 386, 498, 590, 702, 814, 884, 1018, 1088};
    static int16_t key_t[2] = {-1, -1}, key_p[2], key_1[2];
    static float memo[2][18];
    const int t = base[P_TUNING], p = base[DR_GP(g & 1, GP_PITCH)], p1 = base[DR_GP(0, GP_PITCH)];
    int k;
    if (key_t[g & 1] != t || key_p[g & 1] != p || key_1[g & 1] != p1) {
        key_t[g & 1] = (int16_t)t;
        key_p[g & 1] = (int16_t)p;
        key_1[g & 1] = (int16_t)p1;
        for (k = 0; k < 18; k++)
            memo[g & 1][k] = dr_tun_over(g, (float)k, JUST[k % 12] + 1200 * (k / 12)) - (float)k;
    }
    for (k = 0; k < 18; k++)
        tun[k] = memo[g & 1][k];
}

static void nz_after(int g, int ran)        /* (CPU0, no job out) drone g's noise source's part of pl_after (slot 2 + g) */
{
    const int z = 2 + g;
    pl_req_t *q = &pl_job_in.q[z];
    int s;
    if (ran)
        pl_fill[z] += pl_job_in.want[z];
    if (nz_thru[g] && (nz_last[g] == PL_OURS || nz_last[g] == nz_want(g)))
        nz_thru[g] = 0;                     /* through ours: there (the new one fades in now), or back to where it was */
    s = nz_sel(g);
    if (s && s != nz_last[g] && nz_last[g] != PL_OURS && pl_nzx1[g] > 0.0f && nz_old[g] == PL_OURS &&
        pl_load() + PL_ECOST[s] > PL_BUDGET) {
        nz_thru[g] = 1;                     /* the job's budget: through ours, each half over half the time */
        nz_ft[g] *= 0.5f;
        s = PL_OURS;
    }
    if (nz_quiet(g))
        nz_slept[g] = 1;
    else if (!s || nz_last[g] != PL_OURS)
        nz_slept[g] = 0;                    /* ours heard, or an engine on: a change crossfades as before */
    else if (nz_slept[g]) {
        nz_slept[g] = 0;
        nz_wake[g] = 1;                     /* woken from silence: straight in once there (below) */
    }
    if (s && s != nz_last[g]) {
        if (nz_last[g] != PL_OURS && pl_nzx1[g] > 0.0f) {   /* Filtered to Particle or back: the job crossfades them,
                                                             * from the louder one if one was still on its way */
            nz_old[g] = nz_old[g] != PL_OURS && nz_xf[g] < 0.5f ? nz_old[g] : nz_last[g];
            nz_xf[g] = 0.0f;
            nz_xs[g] = 1.0f / (nz_ft[g] * DR_SR);
        }
        nz_last[g] = (uint8_t)s;
    }
    pl_nzx1[g] = s && pl_fill[z] >= BLK ? (nz_wake[g] ? 1.0f : fm_minf(pl_nzx1[g] + (float)BLK / (nz_ft[g] * DR_SR), 1.0f))
                                        : fm_maxf(pl_nzx1[g] - (float)BLK / (nz_ft[g] * DR_SR), 0.0f);
    if (!s || pl_fill[z] >= BLK)
        nz_wake[g] = 0;
    if (!s && pl_nzx1[g] <= 0.0f) {         /* ours alone: nothing made, nothing kept */
        nz_last[g] = nz_old[g] = PL_OURS;
        pl_r[z] += pl_fill[z];
        pl_fill[z] = 0;
    }
    q->eng = nz_last[g];
    q->old = nz_old[g];
    q->x = nz_xf[g];
    q->xs = nz_xs[g];
    q->note = pl_note[g] + 12.0f * pfs[P_NZ_OCT_0 + g];
    while (q->note < 48.0f)                 /* no lower than C3, by octaves (ledger 172): below, its energy is under */
        q->note += 12.0f;                   /* 200 Hz, heard 4-30 dB under our white noise, and it clipped */
    q->g_new = nz_mk(g, nz_last[g]) * nz_nt(nz_last[g], q->note);
    q->g_old = nz_mk(g, nz_old[g]) * nz_nt(nz_old[g], q->note);
    pl_job_in.w[z] = pl_r[z] + pl_fill[z];
    pl_job_in.want[z] = nz_last[g] == PL_OURS ? 0u : PL_RING - pl_fill[z] < BLK ? PL_RING - pl_fill[z] : BLK;
    if (nz_old[g] != PL_OURS) {             /* the crossfade moves on by what this job renders */
        nz_xf[g] += (float)pl_job_in.want[z] * nz_xs[g];
        if (nz_xf[g] >= 1.0f)
            nz_old[g] = PL_OURS;
    }
    nz_knobs(g, nz_last[g], &q->timbre, &q->morph, &q->harm);
    nz_knobs(g, nz_old[g], &q->o_timbre, &q->o_morph, &q->o_harm);
}

/* AUDIO IN (either drone, or both): the block a drone reads next, from the platform's input into the drone's ring: the
 * LOW CUT (Width: off, then 20 Hz .. 1 kHz, 12 dB) and the LEVEL (Wave, its LFO send moves it: 50 is 0 dB, 100 +12).
 * There's one input: it is read once a block, and both drones on it get the same audio, each with its own Level and Low
 * cut. Always a whole block, silence where there's no audio: a short ring would let the drone's oscillator through
 * (pl_ok). The platform fades it out where it stops (a last sample left over dies away here), and it comes back over ~20 ms: no click */
int (*volatile dr_audio_in)(int16_t *d, uint32_t n);
static float ai_z[2][2], ai_lv[2], ai_g, ai_hold;
static float ai_gain(int g)
{
    const float t = dr_xw[g] * 0.02f, hz = 440.0f * fm_exp2f((pl_note[g] - 69.0f) * (1.0f / 12.0f));
    /* the drone lifts a low note's loudness (render_group's mk_, under 55 Hz): taken back out, it isn't a note */
    return t * t * (1.0f / AI_GMAX) * (hz < 55.0f ? fm_sqrtf(fm_maxf(hz, 0.5f) * (1.0f / 55.0f)) : 1.0f);
}
/* CROSS-MOD from a recording: its waveform, moving the other drone's cutoff or pitch a sample at a time, is only noise
 * there. A drone on AUDIO IN gives its LOUDNESS instead, 0..1, a value a block (ai_xmod, below): how far its sound is up
 * from its own quiet to its own loud (both followed over seconds, so a quiet recording moves as much as a loud one),
 * in dB, up at once and down over ~100 ms. After its Low cut and before its Level: turned down it still moves the other */
#define AI_SPAN_MIN 18.0f                   /* dB: a steady sound (rain) stays near its loud, not blown up into jitter */
#define AI_SPAN_MAX 36.0f
#define AI_FLOOR 40.0f                      /* dB over one int16 step: hiss under this (~-50 dBFS) isn't a sound */
static float ai_env[2][2], ai_hi[2], ai_lo[2], ai_bend[2];
/* The LFO's Audio in shape: -1..1 as its other shapes, the knob in the middle. The loudness (dB; up over ~70 ms, down over
 * ~0.6 s) against its own average and its own average distance from it, both over ~10 s (1 s at the start): a recording's
 * volume doesn't matter, or how much it moves, and it finds its middle again where either changes. A steady one (rain) moves
 * less (AL_D_MIN), or its flutter would be blown up; with no sound it comes to rest at 0, the knob */
#define AL_D_MIN 2.0f                       /* dB */
#define AL_N 170.0f                         /* blocks: ~1 s */
static struct { float s, m, d, n, v[2]; } al[2];
static void ai_level(int g, float db)       /* a block's loudness, dB */
{
    float a, x;
    db = fm_maxf(db, AI_FLOOR);
    if (al[g].n == 0.0f) {
        al[g].s = al[g].m = db;
        al[g].d = AL_D_MIN;
    }
    al[g].n = fm_minf(al[g].n + 1.0f, 10.0f * AL_N);
    a = 1.0f / (al[g].n + AL_N);
    al[g].s += (db - al[g].s) * (db > al[g].s ? 0.08f : 0.01f);
    x = al[g].s - al[g].m;
    al[g].m += x * a;
    x = al[g].s - al[g].m;
    al[g].d += (fm_fabsf(x) - al[g].d) * a;
    x = fm_clampf(0.45f * x / fm_maxf(al[g].d, AL_D_MIN), -1.0f, 1.0f);
    al[g].v[0] = al[g].v[1];
    al[g].v[1] = x * (1.5f - 0.5f * x * x);     /* (rounded at its ends) */
}
static void ai_follow(int g, float ms)      /* a block's mean square */
{
    const float db = 3.0103f * fm_log2f(ms + 1.0f), dt = (float)BLK * (1.0f / DR_SR), e = ai_env[g][1];
    float t;
    ai_hi[g] = fm_maxf(db > ai_hi[g] ? ai_hi[g] + (db - ai_hi[g]) * 0.3f : ai_hi[g] - 3.0f * dt, AI_FLOOR);
    ai_lo[g] = db < ai_lo[g] ? ai_lo[g] + (db - ai_lo[g]) * 0.1f : ai_lo[g] + 3.0f * dt;
    t = fm_clampf(1.0f - (ai_hi[g] - db) / fm_clampf(ai_hi[g] - ai_lo[g], AI_SPAN_MIN, AI_SPAN_MAX), 0.0f, 1.0f);
    ai_level(g, db);
    ai_env[g][0] = e;
    ai_env[g][1] = e + (t - e) * (t > e ? 0.6f : 0.06f);
}
static void ai_lfo_at(float t)              /* the LFO's Audio in shape: the louder, where both drones are on it */
{
    float x = -2.0f;
    int g;
    for (g = 0; g < 2; g++)
        if (pl_last[g] == PL_AUDIO)
            x = fm_maxf(x, al[g].v[0] + (al[g].v[1] - al[g].v[0]) * t);
    ai_lfo = x < -1.5f ? 0.0f : x;
}

/* FOLLOW: a note from the recording for the drone's pitch (DR_FO_*), after its Low cut and before its Level. Every choice
 * ends as a note of the Scale (Wander's, on drone I's note) within an octave of the drone's own pitch; at least
 * FO_GAP_S between notes (footsteps came to 150 a minute: too many for the strings); nothing to follow for FO_HOME_S, home.
 * Pitch glide slides between them, as for the knob.
 *  Tone: 46 ms of it (two samples made one: 22 kHz) in the engines' idle area, then searched over the next blocks for its
 *   period (the normalised difference: high notes at 22 kHz, low ones at 11), so no block pays for all of it; hiss and
 *   thumps have none, and it holds.
 *  Bright: its mean frequency (the energy of its slope over its own), within its own range over ~10 s.
 *  Events: loudness that jumps 6 dB over its slow average; each moves to another note, as Wander's clock does. */
#define FO_GAP_S 1.0f
#define FO_HOME_S 8.0f
#define FO_CLEAR 0.80f                      /* how much alike two periods are, to be a note */
#define FO_N 1024
const char *const DR_FO_NAME[DR_NFO] = {"Off", "Tone", "Bright", "Events"};
static struct {
    int16_t *b;                             /* Tone's samples (0: none yet) */
    int n, lag, best;                       /* ... how many; the lag searched next; the best so far */
    float q, q1, pv, nx, ph;                /* its clearness; the last lag's, and the best's two neighbours; the held half-sample */
    float s, lo, hi;                        /* Bright: smoothed, its range */
    float fast, slow;                       /* Events' two averages, dB */
    float want;                             /* the note asked for, semitones from home; how long (blocks) */
    uint16_t held, gap, idle;
    uint8_t mode, armed;
} fo[2];
static int fo_notes(int g, float *o)        /* the Scale's notes within an octave of drone g's pitch, semitones from it */
{
    const float p0 = (float)par[DR_GP(0, GP_PITCH)] * 0.01f;
    const float home = !g ? p0 : par[P_PLINK] ? p0 + (float)par[P_PLINK_OFF] * 0.01f : (float)par[DR_GP(1, GP_PITCH)] * 0.01f;
    const float rel = p0 - home;
    float deg[8];
    const int nd = wander_degs(deg), k0 = (int)fm_floorf(-rel * (1.0f / 12.0f) + 0.5f);
    int n = 0, i, k;
    for (k = k0 - 2; k <= k0 + 2; k++)
        for (i = 0; i < nd; i++) {
            const float x = rel + deg[i] + 12.0f * (float)k;
            if (fm_fabsf(x) <= 12.01f && n < 32)
                o[n++] = x;
        }
    return n;
}
static float fo_near(int g, float x)        /* ... the nearest to x (home itself, if the Scale has none there) */
{
    float o[32], best = 0.0f, d = 1e9f;
    int n = fo_notes(g, o), i;
    for (i = 0; i < n; i++)
        if (fm_fabsf(o[i] - x) < d) {
            d = fm_fabsf(o[i] - x);
            best = o[i];
        }
    return best;
}
static void fo_ask(int g, float x, int need)   /* note x asked for: it counts once it has been for `need` blocks */
{
    fo[g].idle = 0;
    if (fm_fabsf(x - fo[g].want) > 0.05f) {
        fo[g].want = x;
        fo[g].held = 0;
    }
    if (fo[g].held < 1000u)
        fo[g].held++;
    if ((int)fo[g].held >= need && !fo[g].gap && fm_fabsf(x - fo_semi[g]) > 0.05f) {
        fo_semi[g] = x;
        fo[g].gap = (uint16_t)(FO_GAP_S * DR_SR / (float)BLK);
    }
}
static float fo_alike(const int16_t *b, int n, int lag, int st)   /* 1: b repeats after lag; 0: not at all (st 2: at 11 kHz) */
{
    float d = 0.0f, e = 1.0f;
    int i;
    for (i = 0; i < n; i++) {
        const float x = st > 1 ? (float)(b[2 * i] + b[2 * i + 1]) : (float)b[i];
        const float y = st > 1 ? (float)(b[2 * (i + lag)] + b[2 * (i + lag) + 1]) : (float)b[i + lag];
        d += (x - y) * (x - y);
        e += x * x + y * y;
    }
    return 1.0f - d / e;
}
/* the lags, in turn: 3..24 at 22 kHz (900 Hz .. 7 kHz), then 12..150 at 11 kHz (73 .. 900 Hz) */
#define FO_L1 22
#define FO_LAGS (FO_L1 + 139)
static float fo_hz(int k, float off)
{
    return k < FO_L1 ? 0.5f * DR_SR / ((float)(k + 3) + off) : 0.25f * DR_SR / ((float)(k - FO_L1 + 12) + off);
}
static void fo_tone(int g)
{
    int j;
    for (j = 0; j < 9 && fo[g].lag < FO_LAGS; j++, fo[g].lag++) {
        const int k = fo[g].lag;
        const float q = k < FO_L1 ? fo_alike(fo[g].b, 256, k + 3, 1) : fo_alike(fo[g].b, 160, k - FO_L1 + 12, 2);
        if (k == 0 || k == FO_L1)
            fo[g].pv = 2.0f;                /* (a band's first lag is never a peak) */
        if (fo[g].best == k - 1)            /* the lag after the best */
            fo[g].nx = q;
        /* the first clear peak wins: a later one (its octave below) only when it's clearly better */
        if (q > fo[g].pv && q > fo[g].q + (fo[g].q > FO_CLEAR ? 0.05f : 0.0f)) {
            fo[g].q = q;
            fo[g].q1 = fo[g].pv;
            fo[g].best = k;
            fo[g].nx = -1.0f;
        } else if (fo[g].best >= 0 && fo[g].best == k - 1 && q > fo[g].q) {   /* still climbing */
            fo[g].q1 = fo[g].q;
            fo[g].q = q;
            fo[g].best = k;
            fo[g].nx = -1.0f;
        }
        fo[g].pv = q;
    }
    if (fo[g].lag < FO_LAGS)
        return;
    if (fo[g].q > FO_CLEAR && fo[g].nx >= 0.0f && fo[g].nx < fo[g].q && fo[g].q1 <= fo[g].q) {
        const float dd = fo[g].q1 - 2.0f * fo[g].q + fo[g].nx, off = dd < -1e-6f ? 0.5f * (fo[g].q1 - fo[g].nx) / dd : 0.0f;
        const float p0 = (float)par[DR_GP(0, GP_PITCH)] * 0.01f;
        const float home = !g ? p0 : par[P_PLINK] ? p0 + (float)par[P_PLINK_OFF] * 0.01f : (float)par[DR_GP(1, GP_PITCH)] * 0.01f;
        float x = 69.0f + 12.0f * fm_log2f(fo_hz(fo[g].best, fm_clampf(off, -0.5f, 0.5f)) * (1.0f / 440.0f)) - home;
        x -= 12.0f * fm_floorf(x * (1.0f / 12.0f) + 0.5f);   /* into the octave around home */
        fo_ask(g, fo_near(g, x), 1);
    }
    fo[g].n = 0;                            /* the next 46 ms */
}
static void fo_run(int g, float ms, float ds)   /* a block after the Low cut; its mean square, its slope's */
{
    const int m = par[P_PL_HARM_0 + g] < DR_NFO ? par[P_PL_HARM_0 + g] : DR_FO_OFF;
    const float db = 3.0103f * fm_log2f(ms + 1.0f);
    if (m != fo[g].mode || (m == DR_FO_TONE && !fo[g].b)) {
        fo[g].mode = (uint8_t)m;
        fo[g].n = 0;
        fo[g].s = -99.0f;
        fo[g].fast = fo[g].slow = db;
        fo[g].want = fo_semi[g];
        fo[g].held = fo[g].gap = fo[g].idle = 0;
        fo[g].armed = 0;
        if (m == DR_FO_TONE && !fo[g].b) {
            pl_eng_reset(g);                /* (no job is out: pl_after) */
            fo[g].b = pl_eng_borrow(g);
        }
    }
    if (m == DR_FO_OFF) {
        fo_semi[g] = 0.0f;
        return;
    }
    if (fo[g].gap)
        fo[g].gap--;
    if (fo[g].idle < 60000u)
        fo[g].idle++;
    if (m == DR_FO_TONE) {
        if (fo[g].n < FO_N) {               /* 8 blocks of it (ai_shape) ... */
            fo[g].lag = 0;
            fo[g].best = -9;
            fo[g].q = 0.0f;
            if (db < AI_FLOOR)              /* (too quiet: not a note) */
                fo[g].n = 0;
        } else {                            /* ... then 18 to search them */
            fo_tone(g);
        }
    } else if (m == DR_FO_BRIGHT) {
        if (db > AI_FLOOR - 5.0f) {
            const float v = 0.5f * fm_log2f((ds + 1.0f) / (ms + 1.0f));   /* octaves */
            float r, o;
            if (fo[g].s < -90.0f)
                fo[g].s = fo[g].lo = fo[g].hi = v;
            fo[g].s += (v - fo[g].s) * 0.03f;
            fo[g].hi = fm_maxf(fo[g].hi - 0.0015f, fo[g].s);
            fo[g].lo = fm_minf(fo[g].lo + 0.0015f, fo[g].s);
            r = fm_maxf(fo[g].hi - fo[g].lo, 1.5f);
            o = fm_clampf((fo[g].s - 0.5f * (fo[g].hi + fo[g].lo)) / r, -0.5f, 0.5f) * 24.0f;
            fo_ask(g, fo_near(g, o), 26);
        }
    } else {
        float d;
        fo[g].fast += (db - fo[g].fast) * (db > fo[g].fast ? 0.7f : 0.25f);
        d = fo[g].fast - fo[g].slow;
        if (fo[g].armed && d > 6.0f && db > AI_FLOOR - 2.0f) {
            fo[g].armed = 0;
            fo[g].idle = 0;
            if (!fo[g].gap) {
                float o[32], c[32], x = 0.0f;
                int n = fo_notes(g, o), k = 0, i;
                for (i = 0; i < n; i++)
                    if (fm_fabsf(o[i] - fo_semi[g]) > 0.5f && fm_fabsf(o[i] - fo_semi[g]) <= 7.1f)
                        c[k++] = o[i];
                if (k && !(fm_fabsf(fo_semi[g]) > 0.5f && mac_rand() < 0.12f))   /* home, now and then */
                    x = c[(int)(mac_rand() * (float)k) % k];
                fo_ask(g, x, 1);
            }
        } else if (d < 3.0f)
            fo[g].armed = 1;
        fo[g].slow += (db - fo[g].slow) * (db > fo[g].slow ? 0.02f : 0.06f);
    }
    if ((float)fo[g].idle * (float)BLK > FO_HOME_S * DR_SR)
        fo_semi[g] = 0.0f;
}
static uint32_t ai_at(int g)                /* where drone g's next block goes in its ring */
{
    /* (full: the drone isn't reading, it's out: the input kept moving, unheard) */
    return pl_r[g] + (PL_RING - pl_fill[g] < BLK ? PL_RING - BLK : pl_fill[g]);
}
static void ai_shape(int g, const int16_t *raw)   /* the block, through drone g's Low cut and Level, into its ring */
{
    const float cut = pfs[DR_GP(g, GP_WIDTH)];
    const float gc = fm_tanf(FM_PI * 20.0f * fm_exp2f(cut * 0.0564386f) * (1.0f / DR_SR));
    const float a1 = 1.0f / (1.0f + gc * (gc + 1.41421356f)), a2 = gc * a1, a3 = gc * a2;
    const float cx = fm_clampf(cut, 0.0f, 1.0f), lv1 = ai_gain(g), dl = (lv1 - ai_lv[g]) * (1.0f / (float)BLK);
    const uint32_t w = ai_at(g);
    float z0 = ai_z[g][0], z1 = ai_z[g][1], lv = ai_lv[g], ms = 0.0f, ds = 0.0f, px = fo[g].ph;
    int16_t *const cap = fo[g].b && fo[g].mode == DR_FO_TONE && fo[g].n < FO_N ? fo[g].b + fo[g].n : 0;   /* Follow's Tone:
                                             * the sound after the Low cut, before the Level, two samples made one */
    uint32_t j;
    for (j = 0; j < BLK; j++) {
        float x = (float)raw[j];
        const float v3 = x - z1, v1 = a1 * z0 + a2 * v3, v2 = z1 + a2 * z0 + a3 * v3;
        z0 = 2.0f * v1 - z0;
        z1 = 2.0f * v2 - z1;
        x -= cx * (1.41421356f * v1 + v2);
        ms += x * x;
        ds += (x - px) * (x - px);
        if (cap && (j & 1u))
            cap[j >> 1] = (int16_t)fm_clampf(0.5f * (x + px), -32767.0f, 32767.0f);
        px = x;
        lv += dl;
        x = fm_clampf(x * lv, -32767.0f, 32767.0f);
        pl_ring[g][(w + j) & (PL_RING - 1u)] = (int16_t)(x + (x >= 0.0f ? 0.5f : -0.5f));
    }
    ai_lv[g] = lv1;
    fo[g].ph = px;
    ai_follow(g, ms * (1.0f / (float)BLK));
    if (cap)
        fo[g].n += (int)BLK / 2;
    fo_run(g, ms * (1.0f / (float)BLK), ds * (1.0f / (float)BLK));
    if (fm_fabsf(z0) + fm_fabsf(z1) < 1e-3f)    /* (no denormals in the silence) */
        z0 = z1 = 0.0f;
    ai_z[g][0] = z0;
    ai_z[g][1] = z1;
    if (PL_RING - pl_fill[g] >= BLK)
        pl_fill[g] += BLK;
}
static void ai_feed(void)
{
    int (*const in)(int16_t *, uint32_t) = dr_audio_in;
    int16_t raw[BLK];
    const int got = in ? in(raw, BLK) : 0;
    int j, g;
    for (j = 0; j < (int)BLK; j++) {
        float x;
        if (j < got) {
            ai_g = fm_minf(ai_g + 1.0f / 1024.0f, 1.0f);
            ai_hold = x = (float)raw[j] * ai_g;
        } else {
            ai_g = 0.0f;
            x = ai_hold *= 0.99f;
        }
        raw[j] = (int16_t)x;
    }
    if (fm_fabsf(ai_hold) < 1e-3f)
        ai_hold = 0.0f;
    for (g = 0; g < 2; g++)
        if (pl_last[g] == PL_AUDIO)
            ai_shape(g, raw);
}

static void pl_after(int ran)               /* (CPU0, no job out) what the job made counted; the next job's asked */
{
    int g;
    for (g = 0; g < 2; g++) {
        if (ran)
            pl_fill[g] += pl_job_in.want[g];
        pl_req_t *q = &pl_job_in.q[g];
        const int h = g ^ 1;
        int s;
        if (pl_thru[g] && (pl_last[g] == PL_OURS || pl_last[g] == pl_want(g)))
            pl_thru[g] = 0;                 /* through ours: there (the new one fades in now), or back to where it was */
        s = pl_sel(g);
        if (pl_wait[g] > 0.0f)
            pl_wait[g] -= (float)BLK;
        if (!s || s == pl_last[g])
            pl_wait[g] = 0.0f;
        if (s && s != pl_last[g]) {
            int now = 1;
            if (pl_last[g] != PL_OURS && pl_x[g] > 0.0f) {   /* engine to engine: the job crossfades them */
                const float win = pl_wait[g] > 0.0f ? pl_wait[g] : pl_ft[g] * DR_SR;
                /* (drone I is asked first: for drone II, what drone I's job renders now, its last block of a fade
                 * included; for drone I, drone II's state as its job will start) */
                const int h_two = h < g ? pl_job_in.q[h].old != PL_OURS : pl_old[h] != PL_OURS;
                if (s == PL_AUDIO || pl_last[g] == PL_AUDIO) {   /* AUDIO IN to an engine or back: through ours (the job's
                                             * crossfade knows only engines), each half over half the time */
                    pl_thru[g] = 1;
                    pl_fs[g] = 2.0f / (win > PL_FADE_MIN_S * DR_SR ? win : PL_FADE_MIN_S * DR_SR);
                    pl_wait[g] = 0.0f;
                    now = 0;
                } else if (h_two && pl_old[g] == PL_OURS) {
                    /* THE DRONES TAKE TURNS (Evan, 2026-11-22): the other drone is crossfading two engines too; four
                     * at once fill the second core's block (a scene changing both: 3.3 ms of 5.8, late blocks). This
                     * one waits: the other's fade finishes by half this one's time, then this one fades over the
                     * rest, so both are through when this one would have been. Three engines at most. */
                    if (pl_wait[g] <= 0.0f) {
                        const float half = win * 0.5f, left = (1.0f - pl_xf[h]) / pl_xs[h];
                        pl_wait[g] = win;
                        if (left > half)
                            pl_xs[h] = (1.0f - pl_xf[h]) / half;
                    }
                    now = 0;
                } else if (pl_old[g] == PL_OURS && pl_load() + PL_ECOST[s] > PL_BUDGET) {
                    /* the job's budget: through ours, each half over half the time left */
                    pl_thru[g] = 1;
                    pl_fs[g] = 2.0f / (win > PL_FADE_MIN_S * DR_SR ? win : PL_FADE_MIN_S * DR_SR);
                    pl_wait[g] = 0.0f;
                    now = 0;
                } else {                    /* a third before the last is through: from the louder of the two */
                    const float t = win > PL_FADE_MIN_S * DR_SR ? win : PL_FADE_MIN_S * DR_SR;
                    pl_old[g] = pl_old[g] != PL_OURS && pl_xf[g] < 0.5f ? pl_old[g] : pl_last[g];
                    pl_xf[g] = 0.0f;
                    pl_xs[g] = 1.0f / t;
                    pl_wait[g] = 0.0f;
                }
            }
            if (now)
                pl_last[g] = (uint8_t)s;
        }
        if (!s && pl_x[g] <= 0.0f) {        /* ours alone: nothing made, nothing kept */
            pl_last[g] = pl_old[g] = PL_OURS;
            pl_r[g] += pl_fill[g];
            pl_fill[g] = 0;
        }
        if (pl_last[g] != PL_AUDIO) {       /* (its engines' area is theirs again, its pitch its own) */
            fo[g].b = 0;
            fo[g].mode = DR_NFO;
            al[g].n = al[g].v[0] = al[g].v[1] = 0.0f;
            fo_semi[g] = 0.0f;
        }
        pl_plg[g] = (pl_last[g] == PL_AUDIO ? AI_GMAX : PL_GMAX) / 32768.0f;
        if (pl_last[g] == PL_AUDIO) {
            if (grp[g].gf <= 0.0f || fade <= 0.0f)   /* picked, loaded or started while the drone's silent: no fade from the
                                              * oscillator, which would sound for its second */
                pl_x[g] = 1.0f;
        }
        q->eng = pl_last[g] == PL_AUDIO ? PL_OURS : pl_last[g];
        pl_job_in.w[g] = pl_r[g] + pl_fill[g];
        pl_job_in.want[g] = q->eng == PL_OURS ? 0u   /* a block's worth a job at most: the first never takes two */
                          : PL_RING - pl_fill[g] < BLK ? PL_RING - pl_fill[g] : BLK;
        q->old = pl_old[g];
        q->x = pl_xf[g];
        q->xs = pl_xs[g];
        if (pl_old[g] != PL_OURS) {         /* the crossfade moves on by what this job renders */
            pl_xf[g] += (float)pl_job_in.want[g] * pl_xs[g];
            if (pl_xf[g] >= 1.0f)
                pl_old[g] = PL_OURS;
        }
        if (q->eng == PL_STRINGMACH || q->old == PL_STRINGMACH)
            pl_tune(g, q->tun);
        else {                              /* none read it; zeros, so no later engine meets stale offsets */
            int k;
            for (k = 0; k < 18; k++)
                q->tun[k] = 0.0f;
        }
        q->note = pl_note[g];
        q->harm = pfs[P_PL_HARM_0 + g] * 0.01f;   /* as it glides */
        q->timbre = dr_xw[g] * 0.01f;       /* the Osc page's knobs: Wave is Timbre (as X-Wave heard it: the LFO's
                                             * X-Wave send and Wander move it, Evan's engine-aware LFO), Width Morph,
                                             * its LFO a quarter cycle on (row 30(b): the two circle) */
        q->morph = mw_now(g);
        q->o_harm = q->harm;
        q->o_timbre = q->old == PL_ADDITIVE ? pl_add_timbre(q->timbre, q->note) : q->timbre;
        if (q->eng == PL_ADDITIVE)
            q->timbre = pl_add_timbre(q->timbre, q->note);
        q->o_morph = q->morph;
        q->g_new = PL_GAIN[q->eng] * pl_mk(q->eng, q->timbre, q->morph, q->harm, q->note);   /* its knobs as heard */
        q->g_old = PL_GAIN[q->old] * pl_mk(q->old, q->o_timbre, q->morph, q->harm, q->note);
    }
    if (pl_last[0] == PL_AUDIO || pl_last[1] == PL_AUDIO)
        ai_feed();
    nz_after(0, ran);
    nz_after(1, ran);
}

int (*dr_pl_hand)(void);                    /* the platform's: hand the job to CPU1 (1 handed; 0 none: here) */
static int pl_out, pl_ran;                  /* CPU0's: a job is out; the last job ran */
void dr_pl_job(uint32_t arg) { (void)arg; pl_job(); }   /* the job (on the second core) */
static void pl_off(void);
int (*dr_c2_hand)(int st, int pl);          /* (OM_PL_EARLY) the platform's: both jobs as one at the block's start */
int (*dr_pl_wait)(void);                    /* (OM_PL_EARLY) the platform's: that job back */
/* OM_PL_EARLY (the stress test, 2026-11-24): the job asked for and handed over at the block's start, with the strings'
 * (one job: the strings', then the engines'), so it renders beside the whole of CPU0's block, not only the effects.
 * The ring then holds one block ahead at a block's start (the drones read it while the job writes the next): a job
 * asks only for what the drones will read next block, never the samples they read now. The host runs it here too. */
static int pl_start(int st)                 /* (CPU0, the block's start, no job out) 1: handed over with the strings'
                                             * job (st: theirs wanted); 0: the strings' alone is the platform's */
{
    int want;
    if (!OM_PL_EARLY)
        return 0;
    if (!pl_active() && !pl_ran) {
        pl_after(0);
        want = 0;
    } else {
        pl_after(pl_ran);
        pl_ran = 0;
        want = 1;
    }
    if (!dr_st_wait) {                      /* the host and the emulator: here, now */
        if (want) {
            pl_job();
            pl_ran = 1;
        }
        return 0;
    }
    if (!want && !st)
        return 0;
    if (want && !dr_st_avail) {             /* no second core: ours (the strings' job is the platform's to refuse) */
        pl_off();
        want = 0;
        if (!st)
            return 0;
    }
    if (dr_c2_hand && dr_c2_hand(st, want)) {
        pl_out = want;
        return 1;
    }
    if (want)
        pl_off();
    return 0;
}
static void pl_mid(void)                    /* (CPU0, after the strings' wait) what the last job made, the next one */
{
    if (OM_PL_EARLY)
        return;
    if (!pl_active() && !pl_ran) {
        pl_after(0);
        return;
    }
    pl_after(pl_ran);
    pl_ran = 0;
    if (!dr_st_wait) {                      /* the host and the emulator: here, now */
        pl_job();
        pl_ran = 1;
    } else if (dr_st_avail && dr_pl_hand && dr_pl_hand()) {
        pl_out = 1;
    } else {
        pl_off();                           /* no second core: ours */
    }
}
static void pl_end(void)                    /* (CPU0, the block's end) the job back */
{
    if (!pl_out)
        return;
    pl_out = 0;
    if ((OM_PL_EARLY && dr_pl_wait ? dr_pl_wait() : dr_st_wait()) < 0) {   /* the second core retired: ours again */
        dr_st_avail = 0;
        pl_off();
        return;
    }
    pl_ran = 1;
}

static void pl_off(void)                    /* (CPU0) the second core gone: ours again, at once */
{
    int g;
    for (g = 0; g < 2; g++) {               /* the noise sources too: our white .. pink */
        pl_nzx1[g] = 0.0f;
        nz_last[g] = nz_old[g] = PL_OURS;
        pl_r[2 + g] += pl_fill[2 + g];
        pl_fill[2 + g] = 0;
        pl_job_in.want[2 + g] = 0;
    }
    for (g = 0; g < 2; g++) {
        if (pl_last[g] == PL_AUDIO)          /* AUDIO IN isn't the second core's: it plays on */
            continue;
        pl_x[g] = 0.0f;
        pl_old[g] = PL_OURS;
        pl_wait[g] = 0.0f;
        pl_r[g] += pl_fill[g];
        pl_fill[g] = 0;
        pl_job_in.want[g] = 0;
    }
}
