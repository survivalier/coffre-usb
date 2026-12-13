/* Tests de CoffreFS sans montage : appelle directement les opérations FUSE. gcc ... -o test && ./test image */
#include "fusefs.h"
#include <assert.h>
#include <stdio.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("ECHEC ligne %d : %s\n", __LINE__, #c); fails++; } } while (0)

static int nent;
static int comptage(void *b, const char *n, const struct stat *s, off_t o, enum fuse_fill_dir_flags f) { (void)b; (void)n; (void)s; (void)o; (void)f; nent++; return 0; }
static int compter(const char *p) { nent = 0; int r = ops.readdir(p, NULL, comptage, 0, NULL, 0); return r ? r : nent - 2 - (!strcmp(p, "/") ? NVIRT : 0); }

static void ecrire(const char *p, const void *d, size_t n, off_t off) {
    struct fuse_file_info fi = {0};
    int r = ops.create(p, 0644, &fi);
    if (r == -EEXIST) { memset(&fi, 0, sizeof fi); r = ops.open(p, &fi); }
    CHECK(r == 0);
    CHECK(ops.write(p, d, n, off, &fi) == (int)n);
}

int main(int argc, char **argv) {
    const char *img = argv[1];
    F.uid = 1000; F.gid = 1000; virt_init("/media/coffre-1000");
    CHECK(fs_format(img, "12345678") == 0);
    CHECK(fs_est_coffre(img));
    CHECK(fs_ouvrir(img, "87654321") == -EACCES);
    CHECK(fs_ouvrir(img, "12345678") == 0);
    uint64_t libres0 = F.free_b;

    struct stat st;
    CHECK(ops.getattr("/", &st, NULL) == 0 && S_ISDIR(st.st_mode) && st.st_uid == 1000);
    CHECK(compter("/") == 0);

    /* icône virtuelle : lisible, jamais modifiable */
    { struct stat sv2; char b2[600]; struct fuse_file_info f3 = {0}; f3.flags = O_RDONLY;
      CHECK(ops.getattr("/.VolumeIcon.png", &sv2, NULL) == 0 && sv2.st_size > 100 && !(sv2.st_mode & 0222));
      CHECK(ops.open("/.directory", &f3) == 0 && ops.read("/.directory", b2, sizeof b2, 0, &f3) > 10 && !memcmp(b2, "[Desktop Entry]", 15));
      f3.flags = O_WRONLY; CHECK(ops.open("/.directory", &f3) == -EACCES);
      CHECK(ops.unlink("/.xdg-volume-info") == -EACCES && ops.create("/.directory", 0644, &f3) == -EACCES);
      CHECK(ops.rename("/.directory", "/x2", 0) == -EACCES && ops.truncate("/.directory", 0, NULL) == -EACCES); }

    /* petit fichier */
    ecrire("/a.txt", "bonjour", 7, 0);
    char buf[64] = {0}; struct fuse_file_info fi = {0};
    CHECK(ops.open("/a.txt", &fi) == 0 && ops.read("/a.txt", buf, 64, 0, &fi) == 7 && !strcmp(buf, "bonjour"));
    CHECK(ops.getattr("/a.txt", &st, NULL) == 0 && st.st_size == 7);

    /* gros fichier : direct + indirect 1 + indirect 2 (≈ 6 Mo) */
    size_t N = 6u << 20; uint8_t *g = malloc(N), *l = malloc(N);
    for (size_t i = 0; i < N; i++) g[i] = (uint8_t)(i * 31 + (i >> 8));
    memset(&fi, 0, sizeof fi);
    CHECK(ops.create("/gros", 0600, &fi) == 0);
    for (size_t o = 0; o < N; o += 100000) { size_t n = N - o < 100000 ? N - o : 100000; CHECK(ops.write("/gros", (char *)g + o, n, o, &fi) == (int)n); }
    CHECK(ops.read("/gros", (char *)l, N, 0, &fi) == (int)N && !memcmp(g, l, N));

    /* fichier creux : écriture à 1,3 Go -> triple indirection */
    off_t loin = 1300LL << 20;
    ecrire("/creux", "FIN", 3, loin);
    memset(&fi, 0, sizeof fi); CHECK(ops.open("/creux", &fi) == 0);
    memset(buf, 1, 16);
    CHECK(ops.read("/creux", buf, 3, loin, &fi) == 3 && !memcmp(buf, "FIN", 3));
    memset(buf, 1, 16);
    CHECK(ops.read("/creux", buf, 16, 5000, &fi) == 16 && !buf[0] && !buf[15]);
    CHECK(ops.truncate("/creux", 100, NULL) == 0);
    CHECK(ops.getattr("/creux", &st, NULL) == 0 && st.st_size == 100);
    CHECK(ops.unlink("/creux") == 0);

    /* répertoires, beaucoup d'entrées */
    CHECK(ops.mkdir("/d", 0755) == 0);
    CHECK(ops.mkdir("/d", 0755) == -EEXIST);
    char p[64];
    for (int i = 0; i < 700; i++) { snprintf(p, sizeof p, "/d/f%d", i); struct fuse_file_info f2 = {0}; CHECK(ops.create(p, 0644, &f2) == 0); }
    CHECK(compter("/d") == 700);
    CHECK(ops.rmdir("/d") == -ENOTEMPTY);
    for (int i = 0; i < 700; i += 2) { snprintf(p, sizeof p, "/d/f%d", i); CHECK(ops.unlink(p) == 0); }
    CHECK(compter("/d") == 350);
    CHECK(ops.getattr("/d/f1", &st, NULL) == 0 && ops.getattr("/d/f2", &st, NULL) == -ENOENT);

    /* renommages */
    CHECK(ops.mkdir("/e", 0755) == 0);
    CHECK(ops.rename("/a.txt", "/e/b.txt", 0) == 0);
    CHECK(ops.getattr("/a.txt", &st, NULL) == -ENOENT && ops.getattr("/e/b.txt", &st, NULL) == 0 && st.st_size == 7);
    CHECK(ops.rename("/e", "/d/e2", 0) == 0);
    CHECK(ops.getattr("/d/e2/b.txt", &st, NULL) == 0);
    CHECK(ops.rename("/d", "/d/e2/dans", 0) == -EINVAL);
    CHECK(ops.getattr("/", &st, NULL) == 0 && st.st_nlink == 3);       /* seul /d reste */
    ecrire("/x", "1", 1, 0); ecrire("/y", "22", 2, 0);
    CHECK(ops.rename("/x", "/y", 0) == 0 && ops.getattr("/y", &st, NULL) == 0 && st.st_size == 1);
    CHECK(ops.rename("/y", "/gros", 1) == -EEXIST);
    CHECK(ops.symlink("/y", "/lien") == 0);
    CHECK(ops.readlink("/lien", buf, sizeof buf) == 0 && !strcmp(buf, "/y"));
    CHECK(ops.link("/y", "/dur") == 0 && ops.getattr("/y", &st, NULL) == 0 && st.st_nlink == 2);
    CHECK(ops.unlink("/y") == 0 && ops.getattr("/dur", &st, NULL) == 0 && st.st_nlink == 1 && st.st_size == 1);
    CHECK(ops.chmod("/dur", 0600, NULL) == 0 && ops.getattr("/dur", &st, NULL) == 0 && (st.st_mode & 07777) == 0600);

    /* persistance après fermeture / réouverture */
    fs_fermer();
    CHECK(fs_ouvrir(img, "12345678") == 0);
    memset(&fi, 0, sizeof fi);
    CHECK(ops.open("/gros", &fi) == 0 && ops.read("/gros", (char *)l, N, 0, &fi) == (int)N && !memcmp(g, l, N));
    CHECK(compter("/d") == 351);          /* 350 + e2 */

    /* tout supprimer : l'espace doit être rendu */
    for (int i = 1; i < 700; i += 2) { snprintf(p, sizeof p, "/d/f%d", i); CHECK(ops.unlink(p) == 0); }
    CHECK(ops.unlink("/d/e2/b.txt") == 0 && ops.rmdir("/d/e2") == 0 && ops.rmdir("/d") == 0);
    CHECK(ops.unlink("/gros") == 0 && ops.unlink("/lien") == 0 && ops.unlink("/dur") == 0);
    CHECK(compter("/") == 0);
    CHECK(ops.getattr("/", &st, NULL) == 0 && st.st_nlink == 2);
    printf("blocs libres : avant %lu, après %lu\n", (unsigned long)libres0, (unsigned long)F.free_b);
    CHECK(F.free_b == libres0 - 1);            /* seul le bloc du répertoire racine reste */
    struct statvfs sv; CHECK(ops.statfs("/", &sv) == 0 && sv.f_bfree == F.free_b);

    /* intégrité : un secteur modifié est détecté, un secteur déplacé aussi */
    ecrire("/t", "secret", 6, 0);
    fs_fermer();
    int fd = open(img, O_RDWR); uint8_t s1[SECT]; uint64_t cible = 0;
    struct inode n; CHECK(fs_ouvrir(img, "12345678") == 0);
    uint64_t ino; CHECK(namei("/t", &ino) == 0 && iget(ino, &n) == 0); cible = n.d[0];
    fs_fermer();
    pread(fd, s1, SECT, cible * SECT);
    s1[100] ^= 1; pwrite(fd, s1, SECT, cible * SECT); s1[100] ^= 1;
    CHECK(fs_ouvrir(img, "12345678") == 0);
    memset(&fi, 0, sizeof fi); ops.open("/t", &fi);
    CHECK(ops.read("/t", buf, 6, 0, &fi) == -EIO);
    fs_fermer();
    pwrite(fd, s1, SECT, cible * SECT);
    close(fd);
    CHECK(fs_ouvrir(img, "12345678") == 0);
    memset(&fi, 0, sizeof fi); ops.open("/t", &fi);
    CHECK(ops.read("/t", buf, 6, 0, &fi) == 6 && !memcmp(buf, "secret", 6));
    fs_fermer();

    /* aucun texte clair dans l'image */
    {   /* le mot « secret » ne doit apparaître nulle part dans l'image */
        int f = open(img, O_RDONLY); static uint8_t ch[1 << 22]; ssize_t r; int vu = 0; off_t o = 0;
        while ((r = pread(f, ch, sizeof ch, o)) > 0) { if (memmem(ch, r, "secret", 6) || memmem(ch, r, "bonjour", 7)) vu = 1; o += r; }
        close(f); CHECK(!vu);
    }
    printf(fails ? "%d ECHEC(S)\n" : "TOUT EST OK\n", fails);
    return fails != 0;
}
