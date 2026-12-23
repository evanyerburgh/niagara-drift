/* SPDX-License-Identifier: GPL-3.0-only */
/* The quick notes of firmware/src/storage.c on a model of the flash, the power cut at every byte programmed and in every
 * erase, of a save while playing and of the whole save after it: at the next start each object is as it was or as it
 * was saved, never anything else, and once the save said yes, as saved. */
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t nor[0x100000];
static long budget = -1, spent;                /* bytes programmed (an erase counts 64) until the power goes; -1 never */
static jmp_buf dead;
static int erases, progs, longest;
static int st_read(uint32_t off, void *dst, uint32_t n) { memcpy(dst, nor + off, n); return 0; }
static void one(void)
{
    spent++;
    if (budget >= 0 && spent > budget)
        longjmp(dead, 1);
}
static int st_erase(uint32_t off)
{
    uint32_t i, k;
    erases++;
    for (k = 0; k < 64; k++) {                 /* (cut half way: some of it blank, some not) */
        one();
        for (i = k; i < 4096; i += 64)
            nor[off + i] = 0xFF;
    }
    return 0;
}
static int st_prog(uint32_t off, const void *src, uint32_t n)
{
    uint32_t i;
    progs++;
    if ((int)n > longest)
        longest = (int)n;
    if ((off & 0xFFu) + n > 256u) {
        printf("page wrap at %#x\n", off);
        exit(1);
    }
    for (i = 0; i < n; i++) {
        one();
        nor[off + i] &= ((const uint8_t *)src)[i];
    }
    return 0;
}
#include "../firmware/src/app/plat.h"
#include "../firmware/src/storage.c"

static int bad;
static void check(const char *what, int ok)
{
    printf("%-66s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}
static void power_on(void)                     /* the RAM as a start finds it */
{
    memset(nq_at, 0, sizeof nq_at);
    nq_top = 0;
    memset(nq_used, 0, sizeof nq_used);
    memset(nq_cur, 0, sizeof nq_cur);
    memset(st_buf, 0xA5, sizeof st_buf);
    nq_ready = 0;
    budget = -1;
}
#define LEN 3800u
static uint8_t was[LEN], now[LEN], got[ST_PAYLOAD_MAX], start[sizeof nor];
static int is(uint32_t obj, const uint8_t *x) { return st_load(obj, got, sizeof got) == (int)LEN && !memcmp(got, x, LEN); }
static void folded(void) { int n = 0; while (st_fold()) if (++n > 99) break; check("the fold ends", n < 100); }

int main(void)
{
    uint32_t i, k;
    long total, c;
    int ok, said, mid = 0, news = 0;
    srand(1);
    for (i = 0; i < sizeof nor; i++)
        nor[i] = (uint8_t)rand();              /* (whatever was there before us, the notes' room too) */
    for (i = 0; i < LEN; i++)
        was[i] = (uint8_t)(i * 7u);
    memcpy(now, was, LEN);
    for (i = 0; i < 290; i++)                  /* a scene, the sound, a byte or two elsewhere */
        now[900 + i] = (uint8_t)rand(), now[40 + i] ^= (uint8_t)(rand() & 1);
    now[LEN - 1] ^= 1;
    now[0] ^= 1;
    power_on();
    check("no copy yet, no room: save it whole", st_note(OBJ_PROJ, was, LEN) == ST_FULL && st_load(OBJ_PROJ, got, sizeof got) < 0);
    check("saved whole", st_save(OBJ_PROJ, was, LEN) == 0 && is(OBJ_PROJ, was));
    check("... no room for a note before it's been erased", st_note(OBJ_PROJ, now, LEN) == ST_FULL && is(OBJ_PROJ, was));
    folded();
    erases = progs = longest = 0;
    check("a note: written, no erase", st_note(OBJ_PROJ, now, LEN) == 0 && !erases);
    printf("  (%d programs, the longest %d bytes)\n", progs, longest);
    check("... loads as saved", is(OBJ_PROJ, now));
    power_on();
    check("... after a power-off too", is(OBJ_PROJ, now));
    now[2000] ^= 0x55;
    check("a second note over the first", st_note(OBJ_PROJ, now, LEN) == 0 && is(OBJ_PROJ, now));
    check("another object has none of it", st_save(OBJ_BANKB, was, LEN) == 0 && is(OBJ_BANKB, was));
    power_on();
    folded();
    check("folded: as saved, the notes' room blank", is(OBJ_PROJ, now) && nq_blank(NQ_BASE, NQ_BASE + NQ_SECTORS * ST_SECTOR));
    power_on();
    check("... after a power-off too", is(OBJ_PROJ, now) && is(OBJ_BANKB, was));
    check("nothing left to fold", !st_fold());
    {   /* an empty bank's first scene (Evan's FM-1, 2026-12-22: it had the dip) */
        static uint8_t bank[LEN];
        memcpy(bank + 300, now + 900, 290);
        bank[0] = 7;
        erases = 0;
        check("a bank never saved: its first scene a note", st_note(OBJ_BANKD, bank, LEN) == 0 && !erases && is(OBJ_BANKD, bank));
        power_on();
        check("... after a power-off too", is(OBJ_BANKD, bank));
        folded();
        power_on();
        check("... and folded", is(OBJ_BANKD, bank) && is(OBJ_PROJ, now) && nq_blank(NQ_BASE, NQ_BASE + 4 * ST_SECTOR));
        check("... one never saved at all stays none", st_load(OBJ_BANKE, got, sizeof got) < 0);
        check("all of it changed: a note too, with the room for it", st_note(OBJ_BANKE, was, LEN) == 0 && is(OBJ_BANKE, was));
        folded();
    }
    st_note(OBJ_PROJ, was, LEN);
    st_save(OBJ_PROJ, now, LEN);
    power_on();
    check("a whole save after a note wins", is(OBJ_PROJ, now));
    folded();
    for (k = 0; k < 200; k++) {                /* notes until the room is full */
        now[100 + k * 3] ^= 0xFF;
        if (st_note(OBJ_PROJ, now, LEN))
            break;
        memcpy(was, now, LEN);
    }
    printf("  (%u small notes fit)\n", k);
    power_on();
    check("the room full: the last that fitted is kept", k >= 8 && k < 200 && is(OBJ_PROJ, was));
    for (i = 0, ok = 1; i < NQ_SECTORS; i++)
        ok &= nq_blank(NQ_BASE + i * ST_SECTOR + NQ_END, NQ_BASE + (i + 1) * ST_SECTOR);
    check("a sector's last 256 bytes never written", ok);
    folded();
    check("... and folded", is(OBJ_PROJ, was));
    nor[NQ_BASE + 5] = 0;                      /* rot */
    memcpy(now, was, LEN);
    now[77] ^= 1;
    st_note(OBJ_PROJ, now, LEN);
    nor[nq_flash(nq_at[OBJ_PROJ] - 1u) + 36] ^= 4;
    power_on();
    check("a rotten note: the copy as it was", is(OBJ_PROJ, was));
    folded();
    {   /* ... with others before and after it: as the last good one left it, and it saves again */
        uint32_t at2 = 0;
        for (k = 0; k < 4; k++) {
            now[500 + k] ^= 9;
            if (k == 1)
                memcpy(was, now, LEN);
            ok = st_note(OBJ_PROJ, now, LEN) == 0;
            if (k == 2)
                at2 = nq_at[OBJ_PROJ] - 1u;
        }
        nor[nq_flash(at2) + 36] ^= 4;
        power_on();
        check("the third of four notes rotten: as the second left it", ok && is(OBJ_PROJ, was));
        now[501] ^= 1;
        check("... the next save isn't a note on that", st_note(OBJ_PROJ, now, LEN) != 0 && is(OBJ_PROJ, was));
        check("... whole, it's there", st_save(OBJ_PROJ, now, LEN) == 0 && is(OBJ_PROJ, now));
        power_on();
        check("... after a power-off too", is(OBJ_PROJ, now));
        folded();
        memcpy(was, now, LEN);
    }

    {   /* a bank filled in one go while it plays (Evan's FM-1, 2026-12-23: a dip at the fifth new scene, a note over the
         * 1,024 bytes it had then): each save another scene and the sound changed a little, its bank just emptied */
        static uint8_t bank[LEN], sound[LEN];
        int over = 0;
        memset(bank, 0, LEN);
        memcpy(sound, was, LEN);
        st_save(OBJ_BANKC, bank, LEN);
        folded();
        for (k = 0; k < 12; k++) {             /* (12 fill a bank) */
            memcpy(was, bank, LEN);
            for (i = 0; i < 280; i++)
                bank[200 + k * 280 + i] = (uint8_t)rand();
            for (i = 0; i < 150; i++)
                bank[i] = (uint8_t)rand();
            erases = 0;
            i = nq_top;
            if (st_note(OBJ_BANKC, bank, LEN) || erases)
                break;
            over += i / NQ_END != (nq_top - 1u) / NQ_END;
            power_on();
            if (!is(OBJ_BANKC, bank))
                break;
        }
        printf("  (%u new scenes in one go, %d notes over a sector's end, %u bytes of %u)\n", k, over, nq_top, NQ_ROOM);
        check("a bank filled in one go: all of it, no erase", k >= 12 && over);
        power_on();
        check("... the last that fitted is kept", is(OBJ_BANKC, was) || is(OBJ_BANKC, bank));
        folded();
        power_on();
        check("... folded, the room blank", (is(OBJ_BANKC, was) || is(OBJ_BANKC, bank)) &&
              nq_blank(NQ_BASE, NQ_BASE + NQ_SECTORS * ST_SECTOR));
        folded();
        memcpy(was, sound, LEN);
        memcpy(now, sound, LEN);
    }

    /* the power cut, every byte: a note */
    for (i = 0; i < 290; i++)
        now[900 + i] = (uint8_t)rand();
    for (int big = 0; big < 2; big++) {        /* (then one long and over two sectors' ends) */
    if (big) {
        for (i = 700; i < LEN; i++)
            now[i] = (uint8_t)rand();
        memcpy(nor, start, sizeof nor);
        power_on();
        for (i = 0; i < 9; i++) {              /* (some before it) */
            was[60] ^= 3;
            st_note(OBJ_PROJ, was, LEN);
            st_note(OBJ_BANKB, now, LEN - 2600u);
        }
    }
    memcpy(start, nor, sizeof nor);
    power_on();
    spent = 0;
    news = 0;
    check(big ? "a long note, over a sector's end" : "a note", st_note(OBJ_PROJ, now, LEN) == 0);
    if (big)
        check("... it is", (nq_at[OBJ_PROJ] - 1u) / NQ_END != (nq_top - 1u) / NQ_END);
    total = spent;
    for (c = 0, ok = 1; c <= total; c++) {
        memcpy(nor, start, sizeof nor);
        power_on();
        spent = 0;
        budget = c;
        said = 0;
        if (!setjmp(dead))
            said = st_note(OBJ_PROJ, now, LEN) == 0;
        power_on();
        if (is(OBJ_PROJ, now))
            news++;
        else if (said || !is(OBJ_PROJ, was))
            ok = 0;
        now[1] ^= 1;                           /* and it saves again after, the cut note in the way (no room: whole) */
        k = (uint32_t)st_note(OBJ_PROJ, now, LEN);
        if ((int)k == ST_FULL)
            k = (uint32_t)st_save(OBJ_PROJ, now, LEN);
        power_on();
        if (k || !is(OBJ_PROJ, now))
            ok = 0;
        now[1] ^= 1;
    }
    printf("  (%ld cuts, %d of them after the commit)\n", total + 1, news);
    check("cut anywhere in a note: as it was, or as saved", ok && news >= 1);
    }

    /* ... and in the fold */
    memcpy(nor, start, sizeof nor);
    power_on();
    st_note(OBJ_PROJ, now, LEN);
    st_note(OBJ_BANKB, now, LEN);
    memcpy(start, nor, sizeof nor);
    spent = 0;
    while (st_fold())
        ;
    total = spent;
    for (c = 0, ok = 1; c <= total; c++) {
        memcpy(nor, start, sizeof nor);
        power_on();
        spent = 0;
        budget = c;
        if (!setjmp(dead)) {
            while (st_fold())
                ;
        } else {
            mid++;
        }
        power_on();
        if (!is(OBJ_PROJ, now) || !is(OBJ_BANKB, now))
            ok = 0;
        while (st_fold())
            ;
        power_on();
        if (!is(OBJ_PROJ, now) || !is(OBJ_BANKB, now) || !nq_blank(NQ_BASE, NQ_BASE + NQ_SECTORS * ST_SECTOR))
            ok = 0;
    }
    printf("  (%ld cuts, %d mid-way)\n", total + 1, mid);
    check("cut anywhere in the whole save after it: as saved", ok);
    {   /* a long evening: saves of any size to any object, quick or whole, quiet moments, power cuts anywhere */
        static uint8_t live[OBJ_NOBJ][ST_PAYLOAD_MAX], want[ST_PAYLOAD_MAX];
        static int has[OBJ_NOBJ];
        int quick = 0, whole = 0, cuts = 0, len, n;
        memset(nor, 0xFF, sizeof nor);
        memset(has, 0, sizeof has);
        power_on();
        for (k = 0, ok = 1; k < 60000 && ok; k++) {
            const uint32_t o = (uint32_t)rand() % OBJ_NOBJ, what = (uint32_t)rand() % 100u;
            if (what < 3) {
                for (n = rand() % 12; n && st_fold(); n--)
                    ;
                continue;
            }
            len = has[o] && rand() % 50 ? has[o] : 200 + rand() % (int)(ST_PAYLOAD_MAX - 200u);
            for (n = 0; n < len; n++)
                want[n] = n < has[o] ? live[o][n] : 0;
            for (n = rand() % 5; n >= 0; n--) {
                const int from = rand() % len, many = 1 + rand() % (rand() % 4 ? 60 : 400);
                for (i = (uint32_t)from; i < (uint32_t)len && i < (uint32_t)(from + many); i++)
                    want[i] = (uint8_t)rand();
            }
            spent = 0;
            budget = what < 40 ? rand() % 900 : -1;
            said = 0;
            if (!setjmp(dead)) {
                said = st_note(o, want, (uint32_t)len) == 0;
                if (said) {
                    quick++;
                } else {
                    said = st_save(o, want, (uint32_t)len) == 0;
                    whole += said;
                }
                if (!said)
                    ok = 0;
                budget = -1;
            } else {
                cuts++;
                said = 0;
            }
            if (!said || rand() % 8 == 0)
                power_on();
            n = st_load(o, got, sizeof got);
            if (n == len && !memcmp(got, want, (size_t)len)) {
                memcpy(live[o], want, (size_t)len);
                has[o] = len;
            } else if (said || (has[o] ? n != has[o] || memcmp(got, live[o], (size_t)n) : n >= 0)) {
                ok = 0;
            }
            if (k % 50 == 0)
                for (i = 0; i < OBJ_NOBJ && ok; i++) {
                    n = st_load(i, got, sizeof got);
                    ok = has[i] ? n == has[i] && !memcmp(got, live[i], (size_t)n) : n < 0;
                }
        }
        printf("  (%u rounds: %d quick saves, %d whole, %d cut)\n", k, quick, whole, cuts);
        check("a long evening of saves and power cuts: nothing lost", ok && quick > 1000 && cuts > 1000);
    }
    printf("%s\n", bad ? "NOTE TEST FAILED" : "note test passed");
    return bad != 0;
}
