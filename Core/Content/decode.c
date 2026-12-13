/* Deflate and LZMA decoders written for this project (no third-party code).
 * Both decode into a buffer whose exact size is known beforehand, which is the case for zip entries,
 * compressed BSP lumps and GMA files. Inputs are untrusted: every read and write is bounds checked. */
#include "content_internal.h"
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- deflate */

typedef struct { uint16_t count[16], symbol[288]; } huff;

typedef struct {
    const uint8_t *in; size_t n, pos;
    uint32_t bitbuf; int bitcnt;
    uint8_t *out; size_t outn, outpos;
    bool err;
} inf;

static uint32_t inf_bits(inf *s, int need)
{
    while (s->bitcnt < need) {
        if (s->pos >= s->n) { s->err = true; return 0; }
        s->bitbuf |= (uint32_t)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    uint32_t v = s->bitbuf & ((1u << need) - 1);
    s->bitbuf >>= need;
    s->bitcnt -= need;
    return v;
}

/* Returns false when the code lengths over-subscribe the code space. */
static bool huff_build(huff *h, const uint8_t *len, int n)
{
    uint16_t offs[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    int left = 1;
    for (int l = 1; l < 16; l++) {
        left = (left << 1) - h->count[l];
        if (left < 0) return false;
    }
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (uint16_t)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++)
        if (len[i]) h->symbol[offs[len[i]]++] = (uint16_t)i;
    return true;
}

static int huff_decode(inf *s, const huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= (int)inf_bits(s, 1);
        if (s->err) return -1;
        int count = h->count[l];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static const uint16_t len_base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99,
                                       115, 131, 163, 195, 227, 258 };
static const uint8_t len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t dist_base[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
                                        1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static bool inf_codes(inf *s, const huff *lit, const huff *dist)
{
    for (;;) {
        int sym = huff_decode(s, lit);
        if (sym < 0) return false;
        if (sym < 256) {
            if (s->outpos >= s->outn) return false;
            s->out[s->outpos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            size_t len = len_base[sym] + inf_bits(s, len_extra[sym]);
            int ds = huff_decode(s, dist);
            if (ds < 0 || ds >= 30) return false;
            size_t d = dist_base[ds] + inf_bits(s, dist_extra[ds]);
            if (s->err || d > s->outpos || len > s->outn - s->outpos) return false;
            for (size_t i = 0; i < len; i++, s->outpos++) s->out[s->outpos] = s->out[s->outpos - d];
        }
    }
}

static bool inf_dynamic(inf *s)
{
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint8_t lengths[320];
    int nlen = (int)inf_bits(s, 5) + 257, ndist = (int)inf_bits(s, 5) + 1, ncode = (int)inf_bits(s, 4) + 4;
    if (s->err || nlen > 286 || ndist > 30) return false;
    memset(lengths, 0, sizeof lengths);
    for (int i = 0; i < ncode; i++) lengths[order[i]] = (uint8_t)inf_bits(s, 3);
    huff lencode, lit, dist;
    if (!huff_build(&lencode, lengths, 19)) return false;
    int idx = 0;
    uint8_t ll[320];
    while (idx < nlen + ndist) {
        int sym = huff_decode(s, &lencode);
        if (sym < 0) return false;
        if (sym < 16) { ll[idx++] = (uint8_t)sym; continue; }
        int rep, val = 0;
        if (sym == 16) {
            if (idx == 0) return false;
            val = ll[idx - 1];
            rep = 3 + (int)inf_bits(s, 2);
        } else if (sym == 17) rep = 3 + (int)inf_bits(s, 3);
        else rep = 11 + (int)inf_bits(s, 7);
        if (s->err || idx + rep > nlen + ndist) return false;
        while (rep--) ll[idx++] = (uint8_t)val;
    }
    if (ll[256] == 0) return false;
    if (!huff_build(&lit, ll, nlen) || !huff_build(&dist, ll + nlen, ndist)) return false;
    return inf_codes(s, &lit, &dist);
}

static bool inf_fixed(inf *s)
{
    uint8_t l[288 + 30];
    int i = 0;
    for (; i < 144; i++) l[i] = 8;
    for (; i < 256; i++) l[i] = 9;
    for (; i < 280; i++) l[i] = 7;
    for (; i < 288; i++) l[i] = 8;
    for (; i < 288 + 30; i++) l[i] = 5;
    huff lit, dist;
    huff_build(&lit, l, 288);
    huff_build(&dist, l + 288, 30);
    return inf_codes(s, &lit, &dist);
}

nm_status nm_inflate(const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size)
{
    inf s = { .in = in, .n = in_size, .out = out, .outn = out_size };
    int last;
    do {
        last = (int)inf_bits(&s, 1);
        uint32_t type = inf_bits(&s, 2);
        bool ok;
        if (s.err) return NM_ERR_FORMAT;
        if (type == 0) {
            s.bitbuf = 0;
            s.bitcnt = 0;
            if (s.pos + 4 > s.n) return NM_ERR_FORMAT;
            unsigned len = s.in[s.pos] | (unsigned)s.in[s.pos + 1] << 8;
            unsigned nlen = s.in[s.pos + 2] | (unsigned)s.in[s.pos + 3] << 8;
            s.pos += 4;
            if (len != (~nlen & 0xFFFF) || len > s.n - s.pos || len > s.outn - s.outpos) return NM_ERR_FORMAT;
            memcpy(s.out + s.outpos, s.in + s.pos, len);
            s.pos += len;
            s.outpos += len;
            ok = true;
        } else if (type == 1) ok = inf_fixed(&s);
        else if (type == 2) ok = inf_dynamic(&s);
        else ok = false;
        if (!ok || s.err) return NM_ERR_FORMAT;
    } while (!last);
    return s.outpos == out_size ? NM_OK : NM_ERR_FORMAT;
}

/* ------------------------------------------------------------------- LZMA */

typedef struct { uint16_t choice, choice2, low[16][8], mid[16][8], high[256]; } lenc;

typedef struct {
    uint16_t is_match[12 << 4], is_rep[12], is_g0[12], is_g1[12], is_g2[12], is_rep0_long[12 << 4];
    uint16_t pos_slot[4][64], pos_special[115], align[16];
    lenc len, rep_len;
} lzprobs;

typedef struct { const uint8_t *in; size_t n, pos; uint32_t range, code; bool err; } rc;

static uint32_t rc_byte(rc *r)
{
    if (r->pos >= r->n) { r->err = true; return 0; }
    return r->in[r->pos++];
}

static unsigned rc_bit(rc *r, uint16_t *p)
{
    if (r->range < (1u << 24)) { r->range <<= 8; r->code = (r->code << 8) | rc_byte(r); }
    uint32_t bound = (r->range >> 11) * *p;
    if (r->code < bound) { r->range = bound; *p += (2048 - *p) >> 5; return 0; }
    r->range -= bound;
    r->code -= bound;
    *p -= *p >> 5;
    return 1;
}

static unsigned rc_tree(rc *r, uint16_t *p, int bits)
{
    unsigned m = 1;
    for (int i = 0; i < bits; i++) m = (m << 1) | rc_bit(r, p + m);
    return m - (1u << bits);
}

static unsigned rc_rtree(rc *r, uint16_t *p, int bits)
{
    unsigned m = 1, sym = 0;
    for (int i = 0; i < bits; i++) {
        unsigned b = rc_bit(r, p + m);
        m = (m << 1) | b;
        sym |= b << i;
    }
    return sym;
}

static unsigned rc_direct(rc *r, int bits)
{
    unsigned v = 0;
    while (bits--) {
        if (r->range < (1u << 24)) { r->range <<= 8; r->code = (r->code << 8) | rc_byte(r); }
        r->range >>= 1;
        unsigned b = r->code >= r->range;
        if (b) r->code -= r->range;
        v = (v << 1) | b;
    }
    return v;
}

static unsigned lz_len(rc *r, lenc *l, unsigned pos_state)
{
    if (!rc_bit(r, &l->choice)) return rc_tree(r, l->low[pos_state], 3);
    if (!rc_bit(r, &l->choice2)) return 8 + rc_tree(r, l->mid[pos_state], 3);
    return 16 + rc_tree(r, l->high, 8);
}

nm_status nm_lzma_decode(const uint8_t props[5], const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size)
{
    unsigned d = props[0];
    if (d >= 9 * 5 * 5 || in_size < 5 || in[0] != 0) return NM_ERR_FORMAT;
    unsigned lc = d % 9, lp = (d / 9) % 5, pb = d / 45;
    lzprobs *p = malloc(sizeof *p);
    size_t nlit = (size_t)0x300 << (lc + lp);
    uint16_t *lit = malloc(nlit * sizeof *lit);
    if (!p || !lit) { free(p); free(lit); return NM_ERR_MEMORY; }
    for (size_t i = 0; i < sizeof *p / 2; i++) ((uint16_t *)p)[i] = 1024;
    for (size_t i = 0; i < nlit; i++) lit[i] = 1024;

    rc r = { .in = in, .n = in_size, .pos = 5, .range = 0xFFFFFFFFu };
    r.code = (uint32_t)in[1] << 24 | (uint32_t)in[2] << 16 | (uint32_t)in[3] << 8 | in[4];
    size_t pos = 0;
    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
    unsigned state = 0, pbmask = (1u << pb) - 1, lpmask = (1u << lp) - 1;
    nm_status st = NM_OK;

    while (pos < out_size && !r.err) {
        unsigned ps = (unsigned)pos & pbmask;
        if (!rc_bit(&r, &p->is_match[(state << 4) + ps])) {
            unsigned prev = pos ? out[pos - 1] : 0;
            uint16_t *pr = lit + 0x300 * ((((unsigned)pos & lpmask) << lc) + (prev >> (8 - lc)));
            unsigned sym = 1;
            if (state >= 7) {
                if (rep0 >= pos) { st = NM_ERR_FORMAT; break; }
                unsigned mb = out[pos - rep0 - 1];
                do {
                    unsigned mbit = (mb >> 7) & 1;
                    mb <<= 1;
                    unsigned b = rc_bit(&r, pr + ((1 + mbit) << 8) + sym);
                    sym = (sym << 1) | b;
                    if (mbit != b) break;
                } while (sym < 0x100);
            }
            while (sym < 0x100) sym = (sym << 1) | rc_bit(&r, pr + sym);
            out[pos++] = (uint8_t)sym;
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        unsigned len;
        if (rc_bit(&r, &p->is_rep[state])) {
            if (pos == 0) { st = NM_ERR_FORMAT; break; }
            if (!rc_bit(&r, &p->is_g0[state])) {
                if (!rc_bit(&r, &p->is_rep0_long[(state << 4) + ps])) {
                    if (rep0 >= pos) { st = NM_ERR_FORMAT; break; }
                    out[pos] = out[pos - rep0 - 1];
                    pos++;
                    state = state < 7 ? 9 : 11;
                    continue;
                }
            } else {
                uint32_t dist;
                if (!rc_bit(&r, &p->is_g1[state])) dist = rep1;
                else {
                    if (!rc_bit(&r, &p->is_g2[state])) dist = rep2;
                    else { dist = rep3; rep3 = rep2; }
                    rep2 = rep1;
                }
                rep1 = rep0;
                rep0 = dist;
            }
            len = lz_len(&r, &p->rep_len, ps);
            state = state < 7 ? 8 : 11;
        } else {
            rep3 = rep2; rep2 = rep1; rep1 = rep0;
            len = lz_len(&r, &p->len, ps);
            state = state < 7 ? 7 : 10;
            unsigned slot = rc_tree(&r, p->pos_slot[len < 4 ? len : 3], 6);
            if (slot < 4) rep0 = slot;
            else {
                int nd = (int)(slot >> 1) - 1;
                uint32_t dist = (2 | (slot & 1)) << nd;
                if (slot < 14) dist += rc_rtree(&r, p->pos_special + dist - slot - 1, nd);
                else {
                    dist += rc_direct(&r, nd - 4) << 4;
                    dist += rc_rtree(&r, p->align, 4);
                }
                rep0 = dist;
                if (rep0 == 0xFFFFFFFFu) break;      /* end marker */
            }
        }
        len += 2;
        if (rep0 >= pos) { st = NM_ERR_FORMAT; break; }
        size_t n = len < out_size - pos ? len : out_size - pos;
        for (size_t i = 0; i < n; i++, pos++) out[pos] = out[pos - rep0 - 1];
    }
    if (st == NM_OK && (r.err || pos != out_size)) st = NM_ERR_FORMAT;
    free(p);
    free(lit);
    return st;
}
