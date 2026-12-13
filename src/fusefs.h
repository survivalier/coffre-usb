/* Couche FUSE de CoffreFS : traduit les appels du noyau en opérations sur les inodes.
 * Tous les fichiers apparaissent comme appartenant à l'utilisateur qui ouvre le coffre (F.uid / F.gid). */
#ifndef FUSEFS_H
#define FUSEFS_H
#define FUSE_USE_VERSION 31
#include <fuse.h>
#include <sys/statvfs.h>
#include <stdio.h>
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif
#include "coffrefs.h"
#include "icone.h"

#define TAILLE_MAX ((uint64_t)BS * (ND + PPB + (uint64_t)PPB * PPB + (uint64_t)PPB * PPB * PPB))


/* ---------- fichiers virtuels (icône du volume), fournis par le démon, jamais écrits sur la clé ---------- */
#define NVIRT 3
static char virt_dir[512], virt_xdg[512];
static struct { const char *nom; const char *data; size_t len; } virt[NVIRT];
static int64_t virt_t;
static void virt_init(const char *mp) {
    snprintf(virt_dir, sizeof virt_dir, "[Desktop Entry]\nIcon=%s/.VolumeIcon.png\n", mp);
    snprintf(virt_xdg, sizeof virt_xdg, "[Volume Info]\nName=Coffre\nIconPath=.VolumeIcon.png\n");
    virt[0].nom = ".VolumeIcon.png"; virt[0].data = (const char *)icone_png; virt[0].len = sizeof icone_png;
    virt[1].nom = ".directory";      virt[1].data = virt_dir; virt[1].len = strlen(virt_dir);
    virt[2].nom = ".xdg-volume-info"; virt[2].data = virt_xdg; virt[2].len = strlen(virt_xdg);
    virt_t = maintenant();
}
static int virt_find(const char *p) {
    if (p[0] != '/') return -1;
    for (int i = 0; i < NVIRT; i++) if (virt[i].nom && !strcmp(p + 1, virt[i].nom)) return i;
    return -1;
}
#define GARDE(p) do { if (virt_find(p) >= 0) return -EACCES; } while (0)

static int c_getattr(const char *p, struct stat *st, struct fuse_file_info *fi) {
    uint64_t ino; struct inode n; int r, v = virt_find(p);
    if (v >= 0) {
        struct inode f; memset(&f, 0, sizeof f);
        f.mode = S_IFREG | 0444; f.nlink = 1; f.size = virt[v].len; f.atime = f.mtime = f.ctime = virt_t;
        fs_stat(0x7FFFFFF0ULL + v, &f, st);
        return 0;
    }
    if (fi && fi->fh) ino = fi->fh; else if ((r = namei(p, &ino))) return r;
    if ((r = iget(ino, &n))) return r;
    fs_stat(ino, &n, st);
    return 0;
}
struct rd_ctx { void *buf; fuse_fill_dir_t fill; };
static int cb_rd(void *c, const char *nm, uint64_t ino) {
    struct rd_ctx *x = c; (void)ino;
    return x->fill(x->buf, nm, NULL, 0, 0) ? 1 : 0;
}
static int c_readdir(const char *p, void *buf, fuse_fill_dir_t fill, off_t off, struct fuse_file_info *fi, enum fuse_readdir_flags fl) {
    (void)off; (void)fi; (void)fl;
    uint64_t ino; struct inode d; int r;
    if ((r = namei(p, &ino)) || (r = iget(ino, &d))) return r;
    if (!S_ISDIR(d.mode)) return -ENOTDIR;
    fill(buf, ".", NULL, 0, 0); fill(buf, "..", NULL, 0, 0);
    struct rd_ctx x = { buf, fill };
    if (ino == ROOT) for (int i = 0; i < NVIRT; i++) fill(buf, virt[i].nom, NULL, 0, 0);
    return dir_each(&d, cb_rd, &x);
}
static int c_mkdir(const char *p, mode_t m) {
    GARDE(p);
    uint64_t dir; char nm[NAMEMAX + 1]; int r = namei_parent(p, &dir, nm);
    return r ? r : fs_noeud(dir, nm, S_IFDIR | (m & 07777), NULL);
}
static int c_create(const char *p, mode_t m, struct fuse_file_info *fi) {
    GARDE(p);
    uint64_t dir, ino; char nm[NAMEMAX + 1]; int r = namei_parent(p, &dir, nm);
    if (r) return r;
    if ((r = fs_noeud(dir, nm, S_IFREG | (m & 07777), &ino))) return r;
    fi->fh = ino;
    return 0;
}
static int c_mknod(const char *p, mode_t m, dev_t d) {
    GARDE(p);
    (void)d;
    if (!S_ISREG(m)) return -EPERM;
    uint64_t dir; char nm[NAMEMAX + 1]; int r = namei_parent(p, &dir, nm);
    return r ? r : fs_noeud(dir, nm, S_IFREG | (m & 07777), NULL);
}
static int c_unlink(const char *p) {
    GARDE(p);
    uint64_t dir; char nm[NAMEMAX + 1]; int r = namei_parent(p, &dir, nm);
    return r ? r : fs_retirer(dir, nm, 0);
}
static int c_rmdir(const char *p) {
    uint64_t dir; char nm[NAMEMAX + 1]; int r = namei_parent(p, &dir, nm);
    return r ? r : fs_retirer(dir, nm, 1);
}
static int c_rename(const char *a, const char *b, unsigned flags) {
    GARDE(a); GARDE(b);
    if (flags & ~RENAME_NOREPLACE) return -EINVAL;
    uint64_t da, db; char na[NAMEMAX + 1], nb[NAMEMAX + 1]; int r;
    if ((r = namei_parent(a, &da, na)) || (r = namei_parent(b, &db, nb))) return r;
    return fs_renommer(da, na, db, nb, flags & RENAME_NOREPLACE);
}
static int c_open(const char *p, struct fuse_file_info *fi) {
    uint64_t ino; struct inode n; int r;
    if (virt_find(p) >= 0) { if ((fi->flags & O_ACCMODE) != O_RDONLY) return -EACCES; fi->fh = 0; return 0; }
    if ((r = namei(p, &ino)) || (r = iget(ino, &n))) return r;
    if (S_ISDIR(n.mode)) return -EISDIR;
    if (fi->flags & O_TRUNC) {
        if ((r = i_trunc(&n, 0))) return r;
        n.mtime = n.ctime = maintenant();
        if ((r = iput(ino, &n))) return r;
    }
    fi->fh = ino;
    return 0;
}
static int c_read(const char *p, char *buf, size_t sz, off_t off, struct fuse_file_info *fi) {
    uint64_t ino; struct inode n; int r, v = virt_find(p);
    if (v >= 0) {
        if ((size_t)off >= virt[v].len) return 0;
        size_t k = virt[v].len - off; if (k > sz) k = sz;
        memcpy(buf, virt[v].data + off, k);
        return (int)k;
    }
    if (fi && fi->fh) ino = fi->fh; else if ((r = namei(p, &ino))) return r;
    if ((r = iget(ino, &n))) return r;
    return (int)i_read(&n, off, buf, sz);
}
static int c_write(const char *p, const char *buf, size_t sz, off_t off, struct fuse_file_info *fi) {
    GARDE(p);
    uint64_t ino; struct inode n; int r;
    if (fi && fi->fh) ino = fi->fh; else if ((r = namei(p, &ino))) return r;
    if ((r = iget(ino, &n))) return r;
    if ((uint64_t)off + sz > TAILLE_MAX) return -EFBIG;
    if (fi && (fi->flags & O_APPEND)) off = n.size;
    int64_t w = i_write(&n, off, buf, sz);
    if (w > 0) {
        n.mtime = n.ctime = maintenant();
        if ((r = iput(ino, &n))) return r;
    }
    return (int)w;
}
static int c_truncate(const char *p, off_t size, struct fuse_file_info *fi) {
    GARDE(p);
    uint64_t ino; struct inode n; int r;
    if (fi && fi->fh) ino = fi->fh; else if ((r = namei(p, &ino))) return r;
    if ((r = iget(ino, &n))) return r;
    if (S_ISDIR(n.mode)) return -EISDIR;
    if ((uint64_t)size > TAILLE_MAX) return -EFBIG;
    if ((r = i_trunc(&n, size))) return r;
    n.mtime = n.ctime = maintenant();
    return iput(ino, &n);
}
static int c_chmod(const char *p, mode_t m, struct fuse_file_info *fi) {
    GARDE(p);
    uint64_t ino; struct inode n; int r; (void)fi;
    if ((r = namei(p, &ino)) || (r = iget(ino, &n))) return r;
    n.mode = (n.mode & S_IFMT) | (m & 07777); n.ctime = maintenant();
    return iput(ino, &n);
}
static int c_chown(const char *p, uid_t u, gid_t g, struct fuse_file_info *fi) {
    (void)p; (void)u; (void)g; (void)fi;
    return 0;                                   /* propriétaire toujours = utilisateur du coffre */
}
static int c_utimens(const char *p, const struct timespec tv[2], struct fuse_file_info *fi) {
    GARDE(p);
    uint64_t ino; struct inode n; int r; (void)fi;
    if ((r = namei(p, &ino)) || (r = iget(ino, &n))) return r;
    int64_t t = maintenant();
    for (int i = 0; i < 2; i++) {
        int64_t v = tv[i].tv_nsec == UTIME_NOW ? t : tv[i].tv_sec * 1000000000LL + tv[i].tv_nsec;
        if (tv[i].tv_nsec == UTIME_OMIT) continue;
        if (i == 0) n.atime = v; else n.mtime = v;
    }
    n.ctime = t;
    return iput(ino, &n);
}
static int c_symlink(const char *cible, const char *p) {
    GARDE(p);
    uint64_t dir, ino; char nm[NAMEMAX + 1]; struct inode n; int r;
    if (strlen(cible) >= 4096) return -ENAMETOOLONG;
    if ((r = namei_parent(p, &dir, nm)) || (r = fs_noeud(dir, nm, S_IFLNK | 0777, &ino))) return r;
    if ((r = iget(ino, &n))) return r;
    int64_t w = i_write(&n, 0, cible, strlen(cible));
    if (w < 0) { fs_retirer(dir, nm, 0); return (int)w; }
    return iput(ino, &n);
}
static int c_readlink(const char *p, char *buf, size_t sz) {
    uint64_t ino; struct inode n; int r;
    if ((r = namei(p, &ino)) || (r = iget(ino, &n))) return r;
    if (!S_ISLNK(n.mode)) return -EINVAL;
    if (sz == 0) return -EINVAL;
    int64_t l = i_read(&n, 0, buf, sz - 1);
    if (l < 0) return (int)l;
    buf[l] = 0;
    return 0;
}
static int c_link(const char *de, const char *vers) {
    GARDE(de); GARDE(vers);
    uint64_t ino, dir; char nm[NAMEMAX + 1]; struct inode n, d; int r;
    if ((r = namei(de, &ino)) || (r = iget(ino, &n))) return r;
    if (S_ISDIR(n.mode)) return -EPERM;
    if ((r = namei_parent(vers, &dir, nm)) || (r = iget(dir, &d))) return r;
    if ((r = dir_add(&d, nm, ino)) || (r = iput(dir, &d))) return r;
    n.nlink++; n.ctime = maintenant();
    return iput(ino, &n);
}
static int c_statfs(const char *p, struct statvfs *s) {
    (void)p;
    memset(s, 0, sizeof *s);
    s->f_bsize = s->f_frsize = BS; s->f_blocks = F.total - F.data; s->f_bfree = s->f_bavail = F.free_b;
    s->f_files = F.ninodes - 1; s->f_ffree = s->f_favail = F.free_i; s->f_namemax = NAMEMAX;
    return 0;
}
static int c_fsync(const char *p, int ds, struct fuse_file_info *fi) { (void)p; (void)ds; (void)fi; fs_sync(); return 0; }
static int c_flush(const char *p, struct fuse_file_info *fi) { (void)p; (void)fi; return 0; }
static void *c_init(struct fuse_conn_info *c, struct fuse_config *cfg) {
    (void)c;
    cfg->use_ino = 1; cfg->kernel_cache = 0; cfg->nullpath_ok = 0;
    cfg->entry_timeout = 1; cfg->attr_timeout = 1; cfg->negative_timeout = 0;
    return NULL;
}
static void c_destroy(void *u) { (void)u; fs_sync(); }

static const struct fuse_operations ops = {
    .getattr = c_getattr, .readdir = c_readdir, .mkdir = c_mkdir, .create = c_create, .mknod = c_mknod,
    .unlink = c_unlink, .rmdir = c_rmdir, .rename = c_rename, .open = c_open, .read = c_read, .write = c_write,
    .truncate = c_truncate, .chmod = c_chmod, .chown = c_chown, .utimens = c_utimens, .symlink = c_symlink,
    .readlink = c_readlink, .link = c_link, .statfs = c_statfs, .fsync = c_fsync, .flush = c_flush,
    .init = c_init, .destroy = c_destroy,
};
#endif
