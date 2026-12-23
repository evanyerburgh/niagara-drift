/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
 * X0X / OMNI: object map changed (see below). */
/* Persistent storage on the SPI NOR.
 *
 * Every object has an A/B sector pair. A save goes to the copy that is not
 * the current one: erase the sector, program the payload (from offset 256),
 * then the 32-byte header at offset 0 last. The header is the commit record;
 * on load the valid copy with the highest seq wins, so a torn write leaves
 * the previous copy in charge.
 *
 * QUICK NOTES (0.5.1; Evan, 2026-12-22: a save while playing without the dip, and safe a second later). A save's slow
 * part is the erase (8-45 ms, the audio stopped). While a sound plays, st_note writes only what differs from the
 * object as it was last saved, into flash that's erased already: programs of 64 bytes, each under an audio block. The
 * load puts an object's notes over its copy, in their order. Once all is quiet (or at the next start, or before an update)
 * st_fold saves the object whole, as ever, and erases the notes' room for the next time. The idea of a log erased only at a quiet moment: fm1-base's dbgstats.c.
 *
 * Flash access goes through three hooks (also used by the host test):
 *   st_read(off, dst, n)   st_erase(off)   st_prog(off, src, n)
 * and ST_PEEK(off, dst, n), a faster read where a CRC checks what came (the FM-1's: in place, main.c); else st_read
 */
#define ST_MAGIC 0x30583058u                   /* "X0X0": never mistaken for a Felucca object */
#define ST_SECTOR 4096u
#define ST_PAYLOAD_OFF 256u
#define ST_PAYLOAD_MAX (ST_SECTOR - ST_PAYLOAD_OFF)

/* flash map, OMNI (plat.h OBJ_*): the project at 0xFC000 (Felucca's FL_GLOB), the panel calibration at
 * 0xDC000 (Felucca's user-preset area), scene banks B and C at 0x97000 and 0x99000 and the Presets saved over at
 * 0x9B000, D, E and F (v0.3) at 0x9D000, 0xDE000 and 0x9F000 / 0xFE000 (Felucca's main store,
 * above the app area our loader writes, 0x4000..0x93000). 0xE0000..0xE5000 is the update loader's staging area: no
 * object there (the project at 0xFC000 and F's second copy at 0xFE000 are above it, where the update loader never
 * writes: it stops at 0xFC000). The magic is X0X's, so a project is told apart by its own magic (project.c). */
typedef struct {
    uint32_t magic;
    uint16_t type, slot;
    uint32_t seq, len, crc, rsv[2];
    uint32_t hcrc;
} st_hdr_t;

static int st_read(uint32_t off, void *dst, uint32_t n);
static int st_erase(uint32_t off);
static int st_prog(uint32_t off, const void *src, uint32_t n);
#ifndef ST_PEEK
#define ST_PEEK st_read
#endif

static uint32_t st_crc32c(uint32_t c, const void *p, uint32_t n)   /* zlib's crc32(c, p, n): chains */
{
    static const uint32_t T[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};
    const uint8_t *b = p;
    c = ~c;
    while (n--) {
        c ^= *b++;
        c = (c >> 4) ^ T[c & 15u];
        c = (c >> 4) ^ T[c & 15u];
    }
    return ~c;
}
static uint32_t st_crc32(const void *p, uint32_t n) { return st_crc32c(0u, p, n); }   /* zlib CRC-32, 4 bits per step */

static uint32_t st_sector(uint32_t obj, uint32_t copy)  /* flash offset of copy A (0) / B (1) */
{
    static const uint32_t BASE[OBJ_NOBJ] = {0xFC000u, 0xDC000u, 0x97000u, 0x99000u, 0x9B000u, 0x9D000u, 0xDE000u,
                                            0x9F000u};
    if (obj == OBJ_BANKF && copy)             /* F's second copy: the last free sector, after the project's (Felucca
                                               * keeps its FM6 bank's two copies so, 0x9F000 / 0xFE000) */
        return 0xFE000u;
    return (obj < OBJ_NOBJ ? BASE[obj] : 0xFC000u) + copy * ST_SECTOR;
}

static uint8_t st_buf[ST_PAYLOAD_MAX] __attribute__((aligned(4)));

static int st_head(uint32_t obj, uint32_t copy, st_hdr_t *h)   /* commit record valid: 0 */
{
    if (st_read(st_sector(obj, copy), h, sizeof *h))
        return -1;
    if (h->magic != ST_MAGIC || h->type != obj || h->len > ST_PAYLOAD_MAX ||
        h->hcrc != st_crc32(h, sizeof *h - 4u))
        return -1;
    return 0;
}

static int st_body(uint32_t obj, uint32_t copy, const st_hdr_t *h)   /* payload -> st_buf, CRC ok: 0 */
{
    if (ST_PEEK(st_sector(obj, copy) + ST_PAYLOAD_OFF, st_buf, h->len) || st_crc32(st_buf, h->len) != h->crc)
        return -1;
    return 0;
}

static int st_body_ok(uint32_t obj, uint32_t copy, const st_hdr_t *h)   /* the payload's CRC ok: 0; st_buf untouched
                                                                         * (it may hold what a save is writing) */
{
    uint32_t chunk[16], off, c = 0u, base = st_sector(obj, copy) + ST_PAYLOAD_OFF;
    for (off = 0; off < h->len; off += sizeof chunk) {
        const uint32_t n = h->len - off < sizeof chunk ? h->len - off : sizeof chunk;
        if (st_read(base + off, chunk, n))
            return -1;
        c = st_crc32c(c, chunk, n);
    }
    return c == h->crc ? 0 : -1;
}

/* the current copy: the valid one with the highest seq (A on a tie), -1 when
 * neither is valid. Headers first, so only the winner's payload is read (it
 * is left in st_buf); *h gets its header. */
static int st_pick(uint32_t obj, st_hdr_t *h, int keep)   /* keep 0: the winner checked, st_buf untouched */
{
    st_hdr_t a, b;
    int va = st_head(obj, 0, &a) == 0, vb = st_head(obj, 1, &b) == 0;
    if (vb && (!va || b.seq > a.seq)) {
        if ((keep ? st_body(obj, 1, &b) : st_body_ok(obj, 1, &b)) == 0) {
            *h = b;
            return 1;
        }
        vb = 0;
    }
    if (va && (keep ? st_body(obj, 0, &a) : st_body_ok(obj, 0, &a)) == 0) {
        *h = a;
        return 0;
    }
    if (vb && (keep ? st_body(obj, 1, &b) : st_body_ok(obj, 1, &b)) == 0) {
        *h = b;
        return 1;
    }
    return -1;
}
static int st_current(uint32_t obj, st_hdr_t *h) { return st_pick(obj, h, 1); }

/* ---- the quick notes: a log. The room is NQ_SECTORS sectors from NQ_BASE, each but its last 256 bytes, taken as one run
 * of NQ_ROOM bytes (nq_flash: a place in it on the flash). The notes follow each other on 64-byte places, over a sector's
 * end too: a 32-byte header, then what differs from the object as it was (its copy and the notes on it before this one)
 * as runs {offset u16, count u16, bytes}, so a save is as short the tenth time as the first. The header is programmed
 * last (the commit), so a note cut short is no note; the next starts at the sector after it. It names the copy it's on
 * by its seq (a whole save makes it stale) and has the CRC of the object as it comes out: a note that doesn't give
 * exactly what was saved isn't used, nor any after it */
#define NQ_MAGIC 0x32514E4Eu                    /* "NNQ2" */
#define NQ_BASE 0x93000u
#define NQ_SECTORS 4u
#define NQ_END 0xF00u                          /* a sector's room (the update loader's record place after it: erased) */
#define NQ_ROOM (NQ_SECTORS * NQ_END)          /* 15 KB: 38 to 47 new scenes without a stop (real ones, on the host) */
#define NQ_CHAIN 64u                           /* an object's notes at most (nq_cu: 8 bytes each) */
#define NQ_STEP 64u                            /* a program's bytes */
#define ST_FULL (-20)                          /* st_note: no note (no room): save it whole */
typedef struct {
    uint32_t magic;
    uint16_t type, size;                       /* the object; the runs' bytes */
    uint32_t seq, len, crc, dcrc, rsv;         /* the copy it changes; the object with it: length, CRC; the runs' CRC */
    uint32_t hcrc;
} nq_hdr_t;
_Static_assert(sizeof(nq_hdr_t) == 32u, "a note's header");
_Static_assert(NQ_END % NQ_STEP == 0u && NQ_ROOM < 65535u, "a program never over a sector's end; nq_at");
static uint16_t nq_at[OBJ_NOBJ];               /* each object's newest note (its place in the room, + 1), 0 none */
static uint32_t nq_top;                        /* where the free room starts (NQ_ROOM: none left) */
static uint8_t nq_used[NQ_SECTORS];            /* not blank: to be erased once no note is needed */
static uint8_t nq_ready;                       /* the room looked through (nq_look) */
static struct { uint16_t at, end, off, left; } nq_cu[NQ_CHAIN];   /* nq_state: each note's next byte, its end, its run there */
static struct { uint32_t seq, crc; uint16_t len; uint8_t ok, copy; } nq_cur[OBJ_NOBJ];   /* each current copy, once checked: a
                                                * note needn't read it all again first */

static uint32_t nq_flash(uint32_t at) { return NQ_BASE + at / NQ_END * ST_SECTOR + at % NQ_END; }
static uint32_t nq_sector_after(uint32_t at) { return (at / NQ_END + 1u) * NQ_END; }   /* the next sector's start */
static int nq_blank(uint32_t off, uint32_t end)
{
    uint32_t c[16], i;
    for (; off < end; off += sizeof c) {
        if (st_read(off, c, sizeof c))
            return 0;
        for (i = 0; i < 16u; i++)
            if (c[i] != 0xFFFFFFFFu)
                return 0;
    }
    return 1;
}
static int nq_good(uint32_t at, const nq_hdr_t *h)   /* a note's header, read from at: committed, whole */
{
    return h->magic == NQ_MAGIC && h->type < OBJ_NOBJ && h->len <= ST_PAYLOAD_MAX && h->size <= NQ_ROOM - at - sizeof *h &&
           h->hcrc == st_crc32(h, sizeof *h - 4u);
}
static int nq_head(uint32_t at, nq_hdr_t *h)   /* a committed note there: 0. The quick read: a save goes past every note
                                                * before it, more of them the fuller the room */
{
    return ST_PEEK(nq_flash(at), h, sizeof *h) || !nq_good(at, h) ? -1 : 0;
}
static uint32_t nq_next(uint32_t at, uint32_t size)   /* where a note of that size ends */
{
    return at + ((sizeof(nq_hdr_t) + size + NQ_STEP - 1u) & ~(NQ_STEP - 1u));
}
static void nq_look(int all)                   /* the room looked through, as every reader of it goes: where it's free, what's
                                                * to be erased; all (once a start): the newest note of each object too */
{
    uint32_t s, o, at = 0, top = 0;
    nq_hdr_t h;
    for (o = 0; all && o < OBJ_NOBJ; o++)
        nq_at[o] = 0;
    while (at < NQ_ROOM)
        if (nq_head(at, &h) == 0) {
            if (all)
                nq_at[h.type] = (uint16_t)(at + 1u);
            top = at = nq_next(at, h.size);
        } else {                               /* the end, or a cut note: any after it start a sector */
            at = nq_sector_after(at);
        }
    if (top < NQ_ROOM && !nq_blank(nq_flash(top), NQ_BASE + (top / NQ_END + 1u) * ST_SECTOR))
        top = nq_sector_after(top);
    for (s = 0; s < NQ_SECTORS; s++) {
        nq_used[s] = !nq_blank(NQ_BASE + s * ST_SECTOR, NQ_BASE + (s + 1u) * ST_SECTOR);
        if (nq_used[s] && s * NQ_END >= top)
            top = (s + 1u) * NQ_END;
    }
    nq_top = top;
    nq_ready = 1;
}

static void nq_know(uint32_t obj, int copy, const st_hdr_t *h)   /* the current copy, checked; none (-1): nothing, seq 0 (a
                                                                 * whole save's starts at 1), a note's changes then all of it */
{
    nq_cur[obj].seq = copy < 0 ? 0u : h->seq;
    nq_cur[obj].crc = copy < 0 ? 0u : h->crc;
    nq_cur[obj].len = (uint16_t)(copy < 0 ? 0u : h->len);
    nq_cur[obj].copy = (uint8_t)(copy == 1);
    nq_cur[obj].ok = 1;
}
/* the note at at put over st_buf, len bytes of it in use: 0 (*q its header), or -1 (st_buf half changed) */
static int nq_over(uint32_t at, nq_hdr_t *q, uint32_t len)
{
    uint8_t c[NQ_STEP];
    uint32_t i, k, n, off = 0, left = 0, got = 0, dc = 0;
    if (nq_head(at, q))
        return -1;
    for (i = len; i < q->len; i++)
        st_buf[i] = 0;
    for (at += sizeof *q, i = 0; i < q->size; i += n) {
        n = NQ_STEP - ((at + i) & (NQ_STEP - 1u));   /* (never over a sector's end) */
        n = q->size - i < n ? q->size - i : n;
        if (st_read(nq_flash(at + i), c, n))
            return -1;
        dc = st_crc32c(dc, c, n);
        for (k = 0; k < n; k++) {
            if (got < 4u) {                    /* a run's head: its offset, its count */
                if (got < 2u)
                    off = got ? off | (uint32_t)c[k] << 8 : c[k];
                else
                    left = got == 3u ? left | (uint32_t)c[k] << 8 : c[k];
                if (++got == 4u && (!left || off + left > q->len))
                    return -1;
            } else {
                st_buf[off++] = c[k];
                if (!--left)
                    got = 0;
            }
        }
    }
    return got || dc != q->dcrc ? -1 : 0;
}
/* st_buf holds the copy h: its notes put over it, in order. The length with them (h->len without) */
static uint32_t nq_apply(uint32_t obj, int copy, const st_hdr_t *h)
{
    nq_hdr_t q;
    uint32_t at, n, good = NQ_ROOM, len;
    if (!nq_ready)
        nq_look(1);
    if (obj >= OBJ_NOBJ || !nq_at[obj])
        return h->len;
    while (good) {                             /* (again without the last one while what comes out isn't what was saved) */
        uint32_t last = 0, crc = h->crc;
        len = h->len;
        for (at = 0, n = 0; at < good && at < nq_at[obj]; )
            if (nq_head(at, &q)) {
                at = nq_sector_after(at);
            } else {
                if (q.type == obj && q.seq == h->seq) {
                    if (nq_over(at, &q, len)) {
                        crc = ~st_crc32(st_buf, len);
                        last = at;
                        n++;
                        break;
                    }
                    len = q.len;
                    crc = q.crc;
                    last = at;
                    n++;
                }
                at = nq_next(at, q.size);
            }
        if (!n || st_crc32(st_buf, len) == crc)
            return len;
        good = last;                           /* not what was saved: up to that note, on the copy as it was */
        if (copy >= 0)
            st_body(obj, (uint32_t)copy, h);
    }
    return h->len;
}

/* load object into dst (up to max bytes); returns the length, or -1 */
static int st_load(uint32_t obj, void *dst, uint32_t max)
{
    uint32_t i;
    st_hdr_t h;
    int copy = st_current(obj, &h);
    if (obj >= OBJ_NOBJ)
        return -1;
    nq_know(obj, copy, &h);
    if (copy < 0)                              /* never saved whole: a note over nothing, perhaps */
        h.seq = h.len = 0;
    h.len = nq_apply(obj, copy, &h);
    if (copy < 0 && !h.len)
        return -1;
    if (h.len > max)
        h.len = max;
    if (dst == (void *)st_buf) {               /* in place (plat_store_buf): what's past it zeroed, as a fresh buffer */
        for (i = h.len; i < max && i < ST_PAYLOAD_MAX; i++)
            st_buf[i] = 0;
        return (int)h.len;
    }
    for (i = 0; i < h.len; i++)
        ((uint8_t *)dst)[i] = st_buf[i];
    return (int)h.len;
}

/* a note being written: its bytes gathered to NQ_STEP, each step programmed as it fills (dry: only counted) */
static struct { uint8_t b[NQ_STEP]; uint32_t at, n, size, crc; int rc, dry; } nq_w;
static void nq_flush(void)
{
    if (nq_w.n && !nq_w.rc)
        nq_w.rc = st_prog(nq_flash(nq_w.at), nq_w.b, nq_w.n);
    nq_w.at += nq_w.n;
    nq_w.n = 0;
}
static void nq_put(const uint8_t *p, uint32_t n)
{
    nq_w.size += n;
    if (nq_w.dry)
        return;
    nq_w.crc = st_crc32c(nq_w.crc, p, n);
    while (n--) {
        nq_w.b[nq_w.n++] = *p++;
        if (!((nq_w.at + nq_w.n) & (NQ_STEP - 1u)))
            nq_flush();
    }
}
/* the notes on obj's copy found, nq_state's start: how many, or -1 (too many); *len, *crc the object with them */
static int nq_chain(uint32_t obj, uint32_t *len, uint32_t *crc)
{
    nq_hdr_t q;
    uint32_t at = 0;
    int n = 0;
    *len = nq_cur[obj].len;
    *crc = nq_cur[obj].crc;
    while (at < nq_at[obj]) {
        if (nq_head(at, &q)) {
            at = nq_sector_after(at);
            continue;
        }
        if (q.type == obj && q.seq == nq_cur[obj].seq) {
            if (n >= (int)NQ_CHAIN)
                return -1;
            nq_cu[n].at = (uint16_t)(at + sizeof q);
            nq_cu[n].end = (uint16_t)(at + sizeof q + q.size);
            nq_cu[n++].left = 0;
            *len = q.len;
            *crc = q.crc;
        }
        at = nq_next(at, q.size);
    }
    return n;
}
static int nq_peek(uint32_t at, uint8_t *d, uint32_t n)   /* the room read, over a sector's end too */
{
    while (n) {
        const uint32_t to = nq_sector_after(at) - at, m = n < to ? n : to;
        if (ST_PEEK(nq_flash(at), d, m))
            return -7;
        at += m;
        d += m;
        n -= m;
    }
    return 0;
}
/* obj as it was last saved, its NQ_STEP bytes at i, into c: the copy, then its n notes over it in order (i only up from
 * one call to the next: a note's runs go up too) */
static int nq_state(uint32_t obj, int n, uint32_t i, uint8_t *c)
{
    int k;
    uint32_t m;
    for (m = 0; m < NQ_STEP; m++)
        c[m] = 0;
    if (i < nq_cur[obj].len) {
        m = nq_cur[obj].len - i < NQ_STEP ? nq_cur[obj].len - i : NQ_STEP;
        if (ST_PEEK(st_sector(obj, nq_cur[obj].copy) + ST_PAYLOAD_OFF + i, c, m))
            return -7;
    }
    for (k = 0; k < n; k++)
        while (nq_cu[k].left || nq_cu[k].at < nq_cu[k].end) {
            if (!nq_cu[k].left) {
                uint8_t h4[4];
                if (nq_peek(nq_cu[k].at, h4, 4))
                    return -7;
                nq_cu[k].at += 4;
                nq_cu[k].off = (uint16_t)(h4[0] | h4[1] << 8);
                nq_cu[k].left = (uint16_t)(h4[2] | h4[3] << 8);
            }
            if (nq_cu[k].off >= i + NQ_STEP)
                break;
            m = i + NQ_STEP - nq_cu[k].off;
            m = nq_cu[k].left < m ? nq_cu[k].left : m;
            if (nq_cu[k].off < i || !m || nq_peek(nq_cu[k].at, c + nq_cu[k].off - i, m))
                return -7;                     /* (not the runs st_note writes) */
            nq_cu[k].at = (uint16_t)(nq_cu[k].at + m);
            nq_cu[k].off = (uint16_t)(nq_cu[k].off + m);
            nq_cu[k].left = (uint16_t)(nq_cu[k].left - m);
        }
    return 0;
}
/* what differs between obj as it was last saved and p, as runs, from at in the room on (dry: only their size, and that
 * what was last saved reads as it was, by its CRC): 0, or an error */
static int nq_diff(uint32_t obj, const uint8_t *p, uint32_t len, uint32_t at, int dry)
{
    uint8_t c[NQ_STEP];
    uint32_t was = 0, had, crc, i, k, n, run = 0, end = 0;   /* a run: [run, end), none when end is 0 */
    const int notes = nq_chain(obj, &had, &crc);
    if (notes < 0)
        return ST_FULL;
    nq_w.at = at;
    nq_w.n = nq_w.size = nq_w.crc = 0;
    nq_w.rc = 0;
    nq_w.dry = dry;
    for (i = 0; i < len + NQ_STEP || i < had; i += NQ_STEP) {   /* (one step past the end: the last run put) */
        n = i >= len ? 0 : len - i < NQ_STEP ? len - i : NQ_STEP;
        if (nq_state(obj, notes, i, c))
            return -7;
        if (dry && i < had)
            was = st_crc32c(was, c, had - i < NQ_STEP ? had - i : NQ_STEP);
        for (k = 0; k < NQ_STEP; k++)
            if (i + k >= had)
                c[k] = 0;
        for (k = 0; k <= n; k++) {
            const int diff = k < n && c[k] != p[i + k];
            if (end && (diff ? i + k > end + 4u : k == n && !n)) {   /* (a gap of 4 or less costs no more than a new run) */
                uint8_t h4[4] = {(uint8_t)run, (uint8_t)(run >> 8), (uint8_t)(end - run), (uint8_t)((end - run) >> 8)};
                nq_put(h4, 4);
                nq_put(p + run, end - run);
                end = 0;
            }
            if (diff) {
                if (!end)
                    run = i + k;
                end = i + k + 1u;
            }
        }
    }
    if (!dry)
        nq_flush();
    return dry && was != crc ? ST_FULL : nq_w.rc;   /* (it didn't read as it was: no note on that) */
}
/* the object as src, as a note: 0 written and read back, ST_FULL save it whole, else an error */
static int st_note(uint32_t obj, const void *src, uint32_t len)
{
    uint8_t c[NQ_STEP];
    nq_hdr_t q, r;
    uint32_t i, n, at, s, dc = 0;
    int rc;
    if (!nq_ready)
        nq_look(1);
    if (obj >= OBJ_NOBJ || len > ST_PAYLOAD_MAX)
        return -1;
    if (!nq_cur[obj].ok) {
        st_hdr_t h;
        int copy = st_pick(obj, &h, 0);
        nq_know(obj, copy, &h);
    }
    at = nq_top;
    if (at >= NQ_ROOM)
        return ST_FULL;
    if ((rc = nq_diff(obj, src, len, at, 1)) != 0)   /* how much: nothing written yet */
        return rc;
    if (nq_next(at, nq_w.size) > NQ_ROOM)
        return ST_FULL;
    q.magic = NQ_MAGIC;
    q.type = (uint16_t)obj;
    q.size = (uint16_t)nq_w.size;
    q.seq = nq_cur[obj].seq;
    q.len = len;
    q.crc = st_crc32(src, len);
    q.rsv = 0xFFFFFFFFu;
    nq_top = nq_sector_after(nq_next(at, q.size) - 1u);   /* (until it's known good: after one that fails, the next sector) */
    for (s = at / NQ_END; s < NQ_SECTORS && s * NQ_END < nq_next(at, q.size); s++)
        nq_used[s] = 1;
    if ((rc = nq_diff(obj, src, len, at + sizeof q, 0)) != 0)
        return rc;
    q.dcrc = nq_w.crc;
    q.hcrc = st_crc32(&q, sizeof q - 4u);
    if (nq_w.size != q.size)
        return -7;
    for (i = 0; i < q.size; i += n) {          /* read back before the commit: SAVED is said only of what's there */
        n = NQ_STEP - ((at + sizeof q + i) & (NQ_STEP - 1u));
        n = q.size - i < n ? q.size - i : n;
        if (st_read(nq_flash(at + sizeof q + i), c, n))
            return -7;
        dc = st_crc32c(dc, c, n);
    }
    if (dc != q.dcrc)
        return -7;
    if ((rc = st_prog(nq_flash(at), &q, sizeof q)) != 0)
        return rc;
    if (st_read(nq_flash(at), &r, sizeof r) || !nq_good(at, &r) || r.hcrc != q.hcrc)   /* (from the flash itself) */
        return -7;
    nq_at[obj] = (uint16_t)(at + 1u);
    nq_top = nq_next(at, q.size);
    return 0;
}

static int st_save(uint32_t obj, const void *src, uint32_t len)
{
    uint32_t seq, base, off;
    int cur, rc;
    st_hdr_t h;
    if (obj >= OBJ_NOBJ || len > ST_PAYLOAD_MAX)
        return -1;
    nq_cur[obj].ok = 0;                        /* (another copy from here on; its note, if any, stale once it's there) */
    cur = st_pick(obj, &h, 0);                    /* (src may be st_buf: a load in place, changed) */
    seq = cur < 0 ? 0u : h.seq;
    base = st_sector(obj, cur == 0 ? 1u : 0u);       /* write the other copy */
    if (src != (const void *)st_buf)
        for (off = 0; off < len; off++)
            st_buf[off] = ((const uint8_t *)src)[off];    /* the driver wants RAM sources */
    if ((rc = st_erase(base)) != 0)
        return rc;
    for (off = 0; off < len; off += 256u) {
        uint32_t n = len - off > 256u ? 256u : len - off;
        if ((rc = st_prog(base + ST_PAYLOAD_OFF + off, st_buf + off, n)) != 0)
            return rc;
    }
    h.magic = ST_MAGIC;
    h.type = (uint16_t)obj;
    h.slot = (uint16_t)(cur == 0 ? 1 : 0);
    h.seq = seq + 1u;
    h.len = len;
    h.crc = st_crc32(st_buf, len);
    h.rsv[0] = h.rsv[1] = 0xFFFFFFFFu;
    h.hcrc = st_crc32(&h, sizeof h - 4u);
    if ((rc = st_prog(base, &h, sizeof h)) != 0)       /* the commit record, last */
        return rc;
    {   /* read back: a write-protected or failing part must not report SAVED */
        st_hdr_t chk;
        uint32_t c = cur == 0 ? 1u : 0u;
        if (st_head(obj, c, &chk) || chk.seq != h.seq || st_body_ok(obj, c, &chk))
            return -7;
    }
    return 0;
}

/* once all is quiet: one step (a flash erase each) of the notes made whole and their room erased: 1 a step done (more may
 * be left), 0 nothing to do. A cut anywhere loses nothing: a note counts until its object's whole save is there */
static int st_fold(void)
{
    static uint8_t gave_up;                    /* a part that fails: not tried for ever (its notes still load) */
    uint32_t o, s;
    int n, bad;
    if (!nq_ready)
        nq_look(1);
    for (o = 0; o < OBJ_NOBJ && gave_up < 3u; o++) {
        nq_hdr_t q;
        st_hdr_t h;
        if (!nq_at[o])
            continue;
        if (nq_head(nq_at[o] - 1u, &q) == 0 && (st_pick(o, &h, 0) >= 0 ? h.seq : 0u) == q.seq) {
            n = st_load(o, st_buf, sizeof st_buf);
            bad = n < 0 || st_save(o, st_buf, (uint32_t)n) != 0;
            gave_up = (uint8_t)(bad ? gave_up + 1u : 0u);
            if (bad)
                return 1;
        }
        nq_at[o] = 0;                          /* whole, or stale */
        return 1;
    }
    for (o = 0; o < OBJ_NOBJ; o++)
        if (nq_at[o])
            return 0;
    for (s = NQ_SECTORS; s-- && gave_up < 3u; )   /* the last first: what's left still reads from its start */
        if (nq_used[s]) {
            if (st_erase(NQ_BASE + s * ST_SECTOR) || !nq_blank(NQ_BASE + s * ST_SECTOR, NQ_BASE + (s + 1u) * ST_SECTOR)) {
                gave_up++;
                nq_top = NQ_ROOM;              /* (half erased, perhaps: no note till it's looked through again) */
                return 1;
            }
            nq_look(0);                        /* a save may come before the next step: where its note is found again */
            return 1;
        }
    return 0;
}
