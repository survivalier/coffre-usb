/* CoffreFS : système de fichiers propre à Coffre USB (aucun LUKS, aucun ext4).
 *
 * Couche 1 — blocs chiffrés : chaque secteur de 4096 octets = nonce (24) + données (4056) + étiquette (16),
 *   XChaCha20-Poly1305 (libsodium). Le numéro du secteur est authentifié : un secteur copié ailleurs est refusé.
 * Couche 2 — mini système de fichiers (inodes, bitmaps, répertoires, fichiers jusqu'à ~500 Go).
 * Clé : code -> Argon2id -> clé qui déchiffre la clé maître stockée dans l'en-tête (secteur 0).
 *
 * Disposition : 0 en-tête | 1 super-bloc | bitmap inodes | bitmap blocs | table d'inodes | données
 * Format x86_64 little-endian uniquement. */
#ifndef COFFREFS_H
#define COFFREFS_H
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sodium.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SECT 4096
#define NONCE crypto_aead_xchacha20poly1305_ietf_NPUBBYTES
#define TAG   crypto_aead_xchacha20poly1305_ietf_ABYTES
#define BS    (SECT - NONCE - TAG)          /* 4056 octets utiles par secteur */
#define PPB   (BS / 8)                      /* 507 pointeurs par bloc de pointeurs */
#define ND    8                             /* blocs directs */
#define ISZ   128
#define IPB   (BS / ISZ)                    /* 31 inodes par bloc */
#define DESZ  256
#define DPB   (BS / DESZ)                   /* 15 entrées de répertoire par bloc */
#define NAMEMAX 247
#define BITS  ((uint64_t)BS * 8)
#define ROOT  1
#define KDF_OPS 4
#define KDF_MEM (512ULL << 20)

struct hdr {                                /* secteur 0, en clair ; les 48 premiers octets sont authentifiés */
    char magic[8]; uint32_t version, pad; uint64_t ops, mem; uint8_t salt[16];
    uint8_t wn[24]; uint8_t wk[32 + 16];    /* clé maître chiffrée */
};
struct sb {
    char magic[8]; uint64_t total, ninodes, ibm, bbm, itab, data, ibm_n, bbm_n, itab_n;
};
struct inode {
    uint32_t mode, nlink; uint64_t size; int64_t atime, mtime, ctime;   /* ns depuis 1970 */
    uint64_t d[ND], ind[3];
};
struct dent { uint64_t ino; uint8_t len; char name[DESZ - 9]; };
_Static_assert(sizeof(struct inode) == ISZ, "inode");
_Static_assert(sizeof(struct dent) == DESZ, "dent");
_Static_assert(sizeof(struct hdr) <= SECT, "hdr");
_Static_assert(BS % 8 == 0, "BS");

static struct {
    int fd; uint8_t key[32];
    uint64_t total, ninodes, ibm, bbm, itab, data, ibm_n, bbm_n, itab_n;
    uint64_t free_b, free_i, hint_b, hint_i;
    uid_t uid; gid_t gid;
} F = { .fd = -1 };

#define NC 512
static struct { uint64_t blk; int ok; uint8_t d[BS]; } cache[NC];

static int64_t maintenant(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }

/* ---------- couche 1 : secteurs chiffrés ---------- */
static int raw_read(uint64_t b, uint8_t *out) {
    uint8_t s[SECT], ad[8]; unsigned long long ml;
    if (pread(F.fd, s, SECT, (off_t)(b * SECT)) != SECT) return -EIO;
    memcpy(ad, &b, 8);
    if (crypto_aead_xchacha20poly1305_ietf_decrypt(out, &ml, NULL, s + NONCE, BS + TAG, ad, 8, s, F.key)) return -EIO;
    return 0;
}
static int raw_write(uint64_t b, const uint8_t *in) {
    uint8_t s[SECT], ad[8]; unsigned long long cl;
    randombytes_buf(s, NONCE);
    memcpy(ad, &b, 8);
    crypto_aead_xchacha20poly1305_ietf_encrypt(s + NONCE, &cl, in, BS, ad, 8, NULL, s, F.key);
    return pwrite(F.fd, s, SECT, (off_t)(b * SECT)) == SECT ? 0 : -EIO;
}
static int rd(uint64_t b, void *out) {
    if (b == 0 || b >= F.total) return -EIO;
    typeof(cache[0]) *c = &cache[b % NC];
    if (!(c->ok && c->blk == b)) {
        int r = raw_read(b, c->d);
        if (r) { c->ok = 0; return r; }
        c->blk = b; c->ok = 1;
    }
    memcpy(out, c->d, BS);
    return 0;
}
static int wr(uint64_t b, const void *in) {
    if (b == 0 || b >= F.total) return -EIO;
    typeof(cache[0]) *c = &cache[b % NC];
    int r = raw_write(b, in);
    if (r) { c->ok = 0; return r; }
    memcpy(c->d, in, BS); c->blk = b; c->ok = 1;
    return 0;
}
static int rd_part(uint64_t b, size_t off, void *buf, size_t len) {
    uint8_t t[BS]; int r = rd(b, t);
    if (r) return r;
    memcpy(buf, t + off, len);
    return 0;
}
static int wr_part(uint64_t b, size_t off, const void *buf, size_t len) {
    uint8_t t[BS]; int r = rd(b, t);
    if (r) return r;
    memcpy(t + off, buf, len);
    return wr(b, t);
}

/* ---------- bitmaps ---------- */
static int bm_set(uint64_t start, uint64_t i, int v) {
    uint8_t t[BS]; uint64_t blk = start + i / BITS, bit = i % BITS;
    int r = rd(blk, t);
    if (r) return r;
    if (v) t[bit / 8] |= 1 << (bit % 8); else t[bit / 8] &= ~(1 << (bit % 8));
    return wr(blk, t);
}
static int bm_alloc(uint64_t start, uint64_t nbits, uint64_t *hint, uint64_t *out) {
    uint8_t t[BS]; uint64_t nblk = (nbits + BITS - 1) / BITS;
    for (uint64_t k = 0; k < nblk; k++) {
        uint64_t bi = (*hint / BITS + k) % nblk;
        int r = rd(start + bi, t);
        if (r) return r;
        for (size_t j = 0; j < BS; j++) {
            if (t[j] == 0xFF) continue;
            for (int bit = 0; bit < 8; bit++) {
                uint64_t idx = bi * BITS + j * 8 + bit;
                if (idx >= nbits || (t[j] >> bit & 1)) continue;
                t[j] |= 1 << bit;
                if ((r = wr(start + bi, t))) return r;
                *out = idx; *hint = idx + 1;
                return 0;
            }
        }
    }
    return -ENOSPC;
}
static uint64_t bm_libres(uint64_t start, uint64_t nbits) {
    uint8_t t[BS]; uint64_t n = 0, nblk = (nbits + BITS - 1) / BITS;
    for (uint64_t bi = 0; bi < nblk; bi++) {
        if (rd(start + bi, t)) return 0;
        for (size_t j = 0; j < BS; j++) for (int bit = 0; bit < 8; bit++) {
            uint64_t idx = bi * BITS + j * 8 + bit;
            if (idx < nbits && !(t[j] >> bit & 1)) n++;
        }
    }
    return n;
}

static int balloc(uint64_t *b) {
    uint8_t z[BS] = {0}; int r = bm_alloc(F.bbm, F.total, &F.hint_b, b);
    if (r) return r;
    if ((r = wr(*b, z))) { bm_set(F.bbm, *b, 0); return r; }
    F.free_b--;
    return 0;
}
static int bfree(uint64_t b) { int r = bm_set(F.bbm, b, 0); if (!r) F.free_b++; return r; }

/* ---------- inodes ---------- */
static int iget(uint64_t ino, struct inode *in) {
    if (!ino || ino >= F.ninodes) return -ENOENT;
    int r = rd_part(F.itab + ino / IPB, (ino % IPB) * ISZ, in, ISZ);
    if (r) return r;
    return in->mode ? 0 : -ENOENT;
}
static int iput(uint64_t ino, const struct inode *in) { return wr_part(F.itab + ino / IPB, (ino % IPB) * ISZ, in, ISZ); }
static int ialloc(uint64_t *ino) { int r = bm_alloc(F.ibm, F.ninodes, &F.hint_i, ino); if (!r) F.free_i--; return r; }
static int ifree(uint64_t ino) {
    struct inode z; memset(&z, 0, sizeof z);
    int r = iput(ino, &z);
    if (r) return r;
    if ((r = bm_set(F.ibm, ino, 0))) return r;
    F.free_i++;
    return 0;
}

static uint64_t ipow(int l) { uint64_t r = 1; while (l-- > 0) r *= PPB; return r; }

/* *root : pointeur (dans l'inode ou dans un bloc de pointeurs). niveau 0 = bloc de données. */
static int ind_get(uint64_t *root, int level, uint64_t idx, int alloc, uint64_t *out, int *chg) {
    int r;
    if (!*root) {
        if (!alloc) { *out = 0; return 0; }
        if ((r = balloc(root))) return r;
        *chg = 1;
    }
    if (level == 0) { *out = *root; return 0; }
    uint64_t span = ipow(level - 1), i = idx / span, slot;
    if ((r = rd_part(*root, i * 8, &slot, 8))) return r;
    int c2 = 0;
    r = ind_get(&slot, level - 1, idx % span, alloc, out, &c2);
    if (c2 && !r) r = wr_part(*root, i * 8, &slot, 8);
    return r;
}
static int bmap(struct inode *in, uint64_t l, int alloc, uint64_t *out, int *chg) {
    if (l < ND) return ind_get(&in->d[l], 0, 0, alloc, out, chg);
    l -= ND;
    for (int lv = 1; lv <= 3; lv++) {
        if (l < ipow(lv)) return ind_get(&in->ind[lv - 1], lv, l, alloc, out, chg);
        l -= ipow(lv);
    }
    return -EFBIG;
}
static int free_tree(uint64_t *root, int level, uint64_t base, uint64_t first, int *chg) {
    if (!*root || base + ipow(level) <= first) return 0;
    int r;
    if (level == 0) { if ((r = bfree(*root))) return r; *root = 0; *chg = 1; return 0; }
    uint64_t p[PPB], sub = ipow(level - 1); int any = 0, mod = 0;
    if ((r = rd(*root, p))) return r;
    for (uint64_t i = 0; i < PPB; i++) {
        if (p[i]) {
            int c = 0;
            if ((r = free_tree(&p[i], level - 1, base + i * sub, first, &c))) return r;
            if (c) mod = 1;
        }
        if (p[i]) any = 1;
    }
    if (!any) { if ((r = bfree(*root))) return r; *root = 0; *chg = 1; }
    else if (mod) return wr(*root, p);
    return 0;
}

static int64_t i_read(struct inode *in, uint64_t off, void *vbuf, size_t len) {
    uint8_t *buf = vbuf; size_t done = 0;
    if (off >= in->size) return 0;
    if (off + len > in->size) len = in->size - off;
    while (done < len) {
        uint64_t l = (off + done) / BS, pb; size_t o = (off + done) % BS, n = BS - o; int chg = 0, r;
        if (n > len - done) n = len - done;
        if ((r = bmap(in, l, 0, &pb, &chg))) return r;
        if (!pb) memset(buf + done, 0, n);
        else if ((r = rd_part(pb, o, buf + done, n))) return r;
        done += n;
    }
    return (int64_t)done;
}
/* modifie *in (taille, pointeurs) : l'appelant doit faire iput */
static int64_t i_write(struct inode *in, uint64_t off, const void *vbuf, size_t len) {
    const uint8_t *buf = vbuf; size_t done = 0; int r = 0;
    while (done < len) {
        uint64_t l = (off + done) / BS, pb; size_t o = (off + done) % BS, n = BS - o; int chg = 0;
        if (n > len - done) n = len - done;
        if ((r = bmap(in, l, 1, &pb, &chg))) break;
        r = (n == BS) ? wr(pb, buf + done) : wr_part(pb, o, buf + done, n);
        if (r) break;
        done += n;
        if (off + done > in->size) in->size = off + done;
    }
    return done ? (int64_t)done : r;
}
static int i_trunc(struct inode *in, uint64_t ns) {
    if (ns >= in->size) { in->size = ns; return 0; }
    uint64_t first = (ns + BS - 1) / BS, base = ND; int chg = 0, r;
    for (int i = 0; i < ND; i++) if ((r = free_tree(&in->d[i], 0, i, first, &chg))) return r;
    for (int lv = 1; lv <= 3; lv++) {
        if ((r = free_tree(&in->ind[lv - 1], lv, base, first, &chg))) return r;
        base += ipow(lv);
    }
    if (ns % BS) {
        uint64_t pb;
        if ((r = bmap(in, ns / BS, 0, &pb, &chg))) return r;
        if (pb) {
            uint8_t t[BS];
            if ((r = rd(pb, t))) return r;
            memset(t + ns % BS, 0, BS - ns % BS);
            if ((r = wr(pb, t))) return r;
        }
    }
    in->size = ns;
    return 0;
}

/* ---------- répertoires ---------- */
static uint64_t slot_off(uint64_t s) { return (s / DPB) * BS + (s % DPB) * DESZ; }

static int dir_scan(struct inode *d, const char *name, uint64_t *ino, uint64_t *slot, uint64_t *fslot) {
    size_t nl = name ? strlen(name) : 0; uint8_t t[BS];
    if (fslot) *fslot = UINT64_MAX;
    for (uint64_t b = 0; b < d->size / BS; b++) {
        int64_t r = i_read(d, b * BS, t, BS);
        if (r < 0) return (int)r;
        for (unsigned k = 0; k < DPB; k++) {
            struct dent *e = (struct dent *)(t + k * DESZ);
            if (!e->ino) { if (fslot && *fslot == UINT64_MAX) *fslot = b * DPB + k; continue; }
            if (name && e->len == nl && !memcmp(e->name, name, nl)) {
                if (ino) *ino = e->ino;
                if (slot) *slot = b * DPB + k;
                return 0;
            }
        }
    }
    return -ENOENT;
}
static int dir_vide(struct inode *d) {
    uint8_t t[BS];
    for (uint64_t b = 0; b < d->size / BS; b++) {
        int64_t r = i_read(d, b * BS, t, BS);
        if (r < 0) return (int)r;
        for (unsigned k = 0; k < DPB; k++) if (((struct dent *)(t + k * DESZ))->ino) return 0;
    }
    return 1;
}
/* appelle f(nom, ino) pour chaque entrée */
static int dir_each(struct inode *d, int (*f)(void *, const char *, uint64_t), void *ctx) {
    uint8_t t[BS];
    for (uint64_t b = 0; b < d->size / BS; b++) {
        int64_t r = i_read(d, b * BS, t, BS);
        if (r < 0) return (int)r;
        for (unsigned k = 0; k < DPB; k++) {
            struct dent *e = (struct dent *)(t + k * DESZ);
            if (!e->ino) continue;
            char nm[NAMEMAX + 1]; memcpy(nm, e->name, e->len); nm[e->len] = 0;
            if (f(ctx, nm, e->ino)) return 0;
        }
    }
    return 0;
}
/* ajoute une entrée ; modifie *d, l'appelant fait iput(dino, d) */
static int dir_add(struct inode *d, const char *name, uint64_t ino) {
    size_t nl = strlen(name); uint64_t slot, fs, x; struct dent e;
    if (!nl) return -EINVAL;
    if (nl > NAMEMAX) return -ENAMETOOLONG;
    if (!dir_scan(d, name, &x, &slot, &fs)) return -EEXIST;
    if (fs == UINT64_MAX) fs = (d->size / BS) * DPB;
    memset(&e, 0, sizeof e); e.ino = ino; e.len = nl; memcpy(e.name, name, nl);
    int64_t r = i_write(d, slot_off(fs), &e, DESZ);
    if (r < 0) return (int)r;
    if (d->size % BS) d->size = (d->size / BS + 1) * BS;
    d->mtime = d->ctime = maintenant();
    return 0;
}
static int dir_del(struct inode *d, const char *name) {
    uint64_t ino, slot; struct dent z; int r = dir_scan(d, name, &ino, &slot, NULL);
    if (r) return r;
    memset(&z, 0, sizeof z);
    int64_t w = i_write(d, slot_off(slot), &z, DESZ);
    if (w < 0) return (int)w;
    d->mtime = d->ctime = maintenant();
    return 0;
}

/* ---------- chemins ---------- */
static int namei(const char *p, uint64_t *res) {
    uint64_t cur = ROOT; char buf[4096], *s, *c; struct inode in; int r;
    if (strlen(p) >= sizeof buf) return -ENAMETOOLONG;
    strcpy(buf, p);
    for (c = strtok_r(buf, "/", &s); c; c = strtok_r(NULL, "/", &s)) {
        uint64_t next;
        if ((r = iget(cur, &in))) return r;
        if (!S_ISDIR(in.mode)) return -ENOTDIR;
        if ((r = dir_scan(&in, c, &next, NULL, NULL))) return r;
        cur = next;
    }
    *res = cur;
    return 0;
}
static int namei_parent(const char *p, uint64_t *dir, char *name) {
    char buf[4096]; const char *l = strrchr(p, '/');
    if (!l || strlen(p) >= sizeof buf) return -EINVAL;
    if (strlen(l + 1) > NAMEMAX) return -ENAMETOOLONG;
    snprintf(name, NAMEMAX + 1, "%s", l + 1);
    snprintf(buf, sizeof buf, "%.*s", (int)(l - p), p);
    return namei(*buf ? buf : "/", dir);
}

/* ---------- opérations sur les inodes ---------- */
static int fs_noeud(uint64_t dino, const char *name, uint32_t mode, uint64_t *res) {
    struct inode d, n; uint64_t ino, x; int r;
    if ((r = iget(dino, &d))) return r;
    if (!S_ISDIR(d.mode)) return -ENOTDIR;
    if (strlen(name) > NAMEMAX) return -ENAMETOOLONG;
    if (!dir_scan(&d, name, &x, NULL, NULL)) return -EEXIST;
    if ((r = ialloc(&ino))) return r;
    memset(&n, 0, sizeof n);
    n.mode = mode; n.nlink = S_ISDIR(mode) ? 2 : 1; n.atime = n.mtime = n.ctime = maintenant();
    if ((r = iput(ino, &n)) || (r = dir_add(&d, name, ino))) { ifree(ino); return r; }
    if (S_ISDIR(mode)) d.nlink++;
    if ((r = iput(dino, &d))) return r;
    if (res) *res = ino;
    return 0;
}
static int fs_liberer_si_orphelin(uint64_t ino, struct inode *n) {
    int r = 0;
    if (n->nlink) return iput(ino, n);
    if (!S_ISDIR(n->mode) || n->size) { if ((r = i_trunc(n, 0))) return r; }
    return ifree(ino);
}
static int fs_retirer(uint64_t dino, const char *name, int veut_dir) {
    struct inode d, n; uint64_t ino, x; int r;
    if ((r = iget(dino, &d))) return r;
    if ((r = dir_scan(&d, name, &ino, &x, NULL))) return r;
    if ((r = iget(ino, &n))) return r;
    if (veut_dir) {
        if (!S_ISDIR(n.mode)) return -ENOTDIR;
        if ((r = dir_vide(&n)) < 0) return r;
        if (!r) return -ENOTEMPTY;
        n.nlink = 0; d.nlink--;
    } else {
        if (S_ISDIR(n.mode)) return -EISDIR;
        n.nlink--; n.ctime = maintenant();
    }
    if ((r = dir_del(&d, name)) || (r = iput(dino, &d))) return r;
    return fs_liberer_si_orphelin(ino, &n);
}
static int est_descendant(uint64_t dir, uint64_t cible, int prof);
struct ctx_desc { uint64_t cible; int prof, trouve; };
static int cb_desc(void *c, const char *nm, uint64_t ino) {
    struct ctx_desc *x = c; (void)nm;
    if (ino == x->cible || est_descendant(ino, x->cible, x->prof + 1) == 1) { x->trouve = 1; return 1; }
    return 0;
}
/* 1 si cible est dir ou se trouve sous dir */
static int est_descendant(uint64_t dir, uint64_t cible, int prof) {
    struct inode d; struct ctx_desc x = { cible, prof, 0 };
    if (prof > 64 || iget(dir, &d) || !S_ISDIR(d.mode)) return 0;
    if (dir == cible) return 1;
    dir_each(&d, cb_desc, &x);
    return x.trouve;
}
static int fs_renommer(uint64_t da, const char *na, uint64_t db, const char *nb, int noreplace) {
    struct inode a, b, n, t; uint64_t ino, tino, x; int r;
    if (strlen(nb) > NAMEMAX) return -ENAMETOOLONG;
    if ((r = iget(da, &a)) || (r = dir_scan(&a, na, &ino, &x, NULL))) return r;
    if ((r = iget(ino, &n)) || (r = iget(db, &b))) return r;
    if (!S_ISDIR(b.mode)) return -ENOTDIR;
    if (da == db && !strcmp(na, nb)) return 0;
    if (S_ISDIR(n.mode) && est_descendant(ino, db, 0)) return -EINVAL;   /* pas dans lui-même */
    if (!dir_scan(&b, nb, &tino, &x, NULL)) {
        if (noreplace) return -EEXIST;
        if (tino == ino) return 0;
        if ((r = iget(tino, &t))) return r;
        if (S_ISDIR(t.mode) != S_ISDIR(n.mode)) return S_ISDIR(t.mode) ? -EISDIR : -ENOTDIR;
        if ((r = fs_retirer(db, nb, S_ISDIR(t.mode)))) return r;
    }
    if ((r = iget(db, &b)) || (r = dir_add(&b, nb, ino))) return r;
    if (S_ISDIR(n.mode) && da != db) b.nlink++;
    if ((r = iput(db, &b)) || (r = iget(da, &a)) || (r = dir_del(&a, na))) return r;
    if (S_ISDIR(n.mode) && da != db) a.nlink--;
    if ((r = iput(da, &a)) || (r = iget(ino, &n))) return r;
    n.ctime = maintenant();
    return iput(ino, &n);
}
static void fs_stat(uint64_t ino, const struct inode *n, struct stat *st) {
    memset(st, 0, sizeof *st);
    st->st_ino = ino; st->st_mode = n->mode; st->st_nlink = n->nlink; st->st_size = n->size;
    st->st_uid = F.uid; st->st_gid = F.gid; st->st_blksize = BS; st->st_blocks = (n->size + 511) / 512;
    st->st_atim.tv_sec = n->atime / 1000000000LL; st->st_atim.tv_nsec = n->atime % 1000000000LL;
    st->st_mtim.tv_sec = n->mtime / 1000000000LL; st->st_mtim.tv_nsec = n->mtime % 1000000000LL;
    st->st_ctim.tv_sec = n->ctime / 1000000000LL; st->st_ctim.tv_nsec = n->ctime % 1000000000LL;
}

/* ---------- formatage, ouverture, fermeture ---------- */
static void geometrie(uint64_t total, struct sb *s) {
    uint64_t ni = total / 8;
    if (ni < 64) ni = 64;
    if (ni > (1u << 20)) ni = 1u << 20;
    memset(s, 0, sizeof *s); memcpy(s->magic, "COFFRESB", 8);
    s->total = total; s->ninodes = ni;
    s->ibm_n = (ni + BITS - 1) / BITS; s->bbm_n = (total + BITS - 1) / BITS; s->itab_n = (ni + IPB - 1) / IPB;
    s->ibm = 2; s->bbm = s->ibm + s->ibm_n; s->itab = s->bbm + s->bbm_n; s->data = s->itab + s->itab_n;
}
static void sb_vers_F(const struct sb *s) {
    F.total = s->total; F.ninodes = s->ninodes; F.ibm = s->ibm; F.bbm = s->bbm; F.itab = s->itab;
    F.data = s->data; F.ibm_n = s->ibm_n; F.bbm_n = s->bbm_n; F.itab_n = s->itab_n;
}
static int kek(uint8_t *k, const char *code, const uint8_t *salt, uint64_t ops, uint64_t mem) {
    return crypto_pwhash(k, 32, code, strlen(code), salt, ops, mem, crypto_pwhash_ALG_ARGON2ID13) ? -ENOMEM : 0;
}
static void bm_init_bloc(uint8_t *t, uint64_t bi, uint64_t nbits, uint64_t prefixe) {
    memset(t, 0, BS);
    for (uint64_t bit = 0; bit < BITS; bit++) {
        uint64_t idx = bi * BITS + bit;
        if (idx < prefixe || idx >= nbits) t[bit / 8] |= 1 << (bit % 8);
    }
}

/* Formate le périphérique (ou fichier) dev avec le code. Retourne 0 ou -errno. */
static int fs_format(const char *dev, const char *code) {
    if (sodium_init() < 0) return -EIO;
    int fd = open(dev, O_RDWR);
    if (fd < 0) return -errno;
    off_t size = lseek(fd, 0, SEEK_END);
    uint64_t total = size > 0 ? (uint64_t)size / SECT : 0;
    F.fd = fd; memset(cache, 0, sizeof cache);
    struct sb s; geometrie(total, &s);
    if (total < 64 || s.data + 16 > total) { close(fd); F.fd = -1; return -ENOSPC; }

    struct hdr h; uint8_t k[32], sect[SECT], ad[48], master[32]; unsigned long long cl;
    memset(&h, 0, sizeof h); memcpy(h.magic, "COFFREFS", 8); h.version = 1; h.ops = KDF_OPS; h.mem = KDF_MEM;
    randombytes_buf(h.salt, sizeof h.salt); randombytes_buf(h.wn, sizeof h.wn); randombytes_buf(master, 32);
    int r = kek(k, code, h.salt, h.ops, h.mem);
    if (r) goto fin;
    memcpy(ad, &h, 48);
    crypto_aead_xchacha20poly1305_ietf_encrypt(h.wk, &cl, master, 32, ad, 48, NULL, h.wn, k);
    memset(sect, 0, sizeof sect); memcpy(sect, &h, sizeof h);
    if (pwrite(fd, sect, SECT, 0) != SECT) { r = -EIO; goto fin; }

    memcpy(F.key, master, 32); sb_vers_F(&s);
    uint8_t t[BS];
    memset(t, 0, BS); memcpy(t, &s, sizeof s);
    if ((r = raw_write(1, t))) goto fin;
    for (uint64_t i = 0; i < s.ibm_n; i++) {
        bm_init_bloc(t, i, s.ninodes, 2);                    /* inodes 0 (inutilisé) et 1 (racine) */
        if ((r = raw_write(s.ibm + i, t))) goto fin;
    }
    for (uint64_t i = 0; i < s.bbm_n; i++) {
        bm_init_bloc(t, i, s.total, s.data);                 /* métadonnées déjà occupées */
        if ((r = raw_write(s.bbm + i, t))) goto fin;
    }
    memset(t, 0, BS);
    for (uint64_t i = 0; i < s.itab_n; i++) if ((r = raw_write(s.itab + i, t))) goto fin;
    struct inode root; memset(&root, 0, sizeof root);
    root.mode = S_IFDIR | 0700; root.nlink = 2; root.atime = root.mtime = root.ctime = maintenant();
    memcpy(t + (ROOT % IPB) * ISZ, &root, ISZ);
    if ((r = raw_write(s.itab + ROOT / IPB, t))) goto fin;
    fsync(fd);
fin:
    sodium_memzero(F.key, 32); sodium_memzero(master, 32); sodium_memzero(k, 32);
    close(fd); F.fd = -1; memset(cache, 0, sizeof cache);
    return r;
}

static int fs_est_coffre(const char *dev) {
    char m[8]; int fd = open(dev, O_RDONLY); if (fd < 0) return 0;
    int ok = pread(fd, m, 8, 0) == 8 && !memcmp(m, "COFFREFS", 8);
    close(fd);
    return ok;
}

/* Ouvre le coffre. 0 = ouvert ; -EACCES = mauvais code ; autre -errno = erreur. */
static int fs_ouvrir(const char *dev, const char *code) {
    if (sodium_init() < 0) return -EIO;
    int fd = open(dev, O_RDWR);
    if (fd < 0) return -errno;
    uint8_t sect[SECT], k[32], ad[48], master[32]; struct hdr h; unsigned long long ml; int r;
    if (pread(fd, sect, SECT, 0) != SECT) { close(fd); return -EIO; }
    memcpy(&h, sect, sizeof h);
    if (memcmp(h.magic, "COFFREFS", 8) || h.version != 1 || h.ops < 3 || h.ops > 100 ||
        h.mem < (64ULL << 20) || h.mem > (2048ULL << 20)) { close(fd); return -EINVAL; }
    if ((r = kek(k, code, h.salt, h.ops, h.mem))) { close(fd); return r; }
    memcpy(ad, &h, 48);
    if (crypto_aead_xchacha20poly1305_ietf_decrypt(master, &ml, NULL, h.wk, 48, ad, 48, h.wn, k)) {
        sodium_memzero(k, 32); close(fd); return -EACCES;
    }
    sodium_memzero(k, 32);
    off_t size = lseek(fd, 0, SEEK_END);
    F.fd = fd; memcpy(F.key, master, 32); sodium_memzero(master, 32); memset(cache, 0, sizeof cache);
    F.total = (uint64_t)size / SECT;                       /* provisoire pour lire le super-bloc */
    uint8_t t[BS]; struct sb s;
    if ((r = raw_read(1, t))) goto echec;
    memcpy(&s, t, sizeof s);
    struct sb attendu; geometrie(s.total, &attendu);
    if (memcmp(s.magic, "COFFRESB", 8) || s.total > (uint64_t)size / SECT || memcmp(&s, &attendu, sizeof s)) { r = -EINVAL; goto echec; }
    sb_vers_F(&s);
    F.hint_b = F.data; F.hint_i = 0;
    F.free_b = bm_libres(F.bbm, F.total); F.free_i = bm_libres(F.ibm, F.ninodes);
    return 0;
echec:
    sodium_memzero(F.key, 32); close(fd); F.fd = -1;
    return r;
}
static void fs_sync(void) { if (F.fd >= 0) fsync(F.fd); }
static void fs_fermer(void) {
    if (F.fd < 0) return;
    fsync(F.fd); sodium_memzero(F.key, 32); memset(cache, 0, sizeof cache); close(F.fd); F.fd = -1;
}
#endif
