#include "commun.h"
#include "fusefs.h"
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/types.h>

static char mp[64], p2[80];
static volatile sig_atomic_t fin;
static volatile int boucle_finie;
static int sigp[2];
static struct fuse *fusefs;
static pthread_t veilleur;

static void nettoyer(void) {
    if (strstr(outils, "/var/tmp/coffre.")) CMD("/bin/rm", "-rf", outils);
}
static void stop(int s) { (void)s; fin = 1; if (write(sigp[1], "x", 1) < 0) {} }
static void dire(const char *m) { puts(m); fflush(stdout); }
static int monte(void) { return CMD("mountpoint", "-q", mp) == 0; }

/* démonte le coffre ; les programmes qui l'utilisent encore sont arrêtés */
static void demonter(void) {
    if (monte() && CMD("umount", mp)) {
        CMD("fuser", "-km", mp);
        sleep(1);
        if (CMD("umount", mp)) CMD("umount", "-l", mp);
    }
}
static gid_t gid_de(uid_t uid) {
    FILE *f = fopen("/etc/passwd", "r");
    char l[512]; unsigned a, b; gid_t g = uid;
    while (f && fgets(l, sizeof l, f))
        if (sscanf(l, "%*[^:]:%*[^:]:%u:%u", &a, &b) == 2 && a == uid) { g = b; break; }
    if (f) fclose(f);
    return g;
}

/* Surveille l'interface, la clé et les signaux pendant que le coffre est monté */
static void *veille(void *a) {
    (void)a;
    char buf[256]; size_t n = 0;
    while (!fin) {
        struct pollfd pf[2] = {{0, POLLIN, 0}, {sigp[0], POLLIN, 0}};
        int r = poll(pf, 2, 1000);
        if (fin || access(p2, F_OK)) break;            /* signal, ou clé retirée */
        if (r <= 0) continue;
        if (pf[1].revents) break;
        if (pf[0].revents & (POLLIN | POLLHUP)) {
            char c;
            if (read(0, &c, 1) != 1) break;            /* interface fermée */
            if (c == '\n') { buf[n] = 0; n = 0; if (!strcmp(buf, "EJECTER")) break; }
            else if (n < sizeof buf - 1) buf[n++] = c;
        }
    }
    fin = 1;
    if (!boucle_finie) demonter();                     /* la boucle FUSE se termine avec le démontage */
    for (int i = 0; i < 50 && !boucle_finie; i++) usleep(100000);
    if (!boucle_finie) { fs_fermer(); _exit(0); }      /* démontage bloqué : tout est déjà écrit, le gardien nettoie */
    return NULL;
}

int main(int argc, char **argv) {
    const char *u = getenv("PKEXEC_UID");
    if (readlink("/proc/self/exe", outils, sizeof outils - 1) <= 0) return 1;
    *strrchr(outils, '/') = 0;             /* dossier temporaire root */
    if (!u || argc != 2 || geteuid()) return 1;
    uid_t uid = atoi(u);
    snprintf(mp, sizeof mp, "/media/coffre-%u", uid);

    char *p1 = realpath(argv[1], NULL), parent[64], disque[80], l1[80], tran[32];
    if (!p1 || LIRE(parent, "lsblk", "-no", "PKNAME", p1)) goto pas_une_cle;
    parent[strcspn(parent, "\n ")] = 0;
    snprintf(disque, sizeof disque, "/dev/%s", parent);
    if (LIRE(tran, "lsblk", "-dno", "TRAN", disque) || strncmp(tran, "usb", 3)) goto pas_une_cle;
    if (!partition(disque, 1, l1, sizeof l1) || strcmp(l1, p1)) goto pas_une_cle;
    if (!partition(disque, 2, p2, sizeof p2) || !fs_est_coffre(p2)) goto pas_une_cle;
    if (monte()) { dire("erreur Un coffre est déjà ouvert."); nettoyer(); return 1; }

    /* Gardien : démonte le coffre même après un kill -9 du daemon */
    int g[2];
    if (pipe(g)) return 1;
    pid_t fils = fork();
    if (fils < 0) return 1;
    if (fils == 0) {
        char c;
        setsid();
        close(g[1]);
        while (read(g[0], &c, 1) > 0) {}
        CMD("umount", "-l", mp);           /* sans « mountpoint » : un montage FUSE orphelin n'est plus lisible */
        rmdir(mp);
        nettoyer();
        _exit(0);
    }
    close(g[0]);
    fcntl(g[1], F_SETFD, FD_CLOEXEC);
    if (pipe(sigp)) return 1;
    fcntl(sigp[1], F_SETFL, O_NONBLOCK);
    signal(SIGTERM, stop); signal(SIGINT, stop); signal(SIGHUP, stop);
    signal(SIGPIPE, SIG_IGN);

    int echecs = 0, ok = 0;
    char tampon[256];
    size_t n = 0;
    dire("pret");
    while (!fin && !ok) {
        struct pollfd pf[2] = {{0, POLLIN, 0}, {sigp[0], POLLIN, 0}};
        if (poll(pf, 2, 1000) <= 0) continue;
        if (pf[1].revents) break;
        if (read(0, tampon + n, 1) != 1) break;      /* interface fermée */
        if (tampon[n] != '\n') { if (++n >= sizeof tampon - 1) break; continue; }
        tampon[n] = 0; n = 0;
        if (!strcmp(tampon, "EJECTER")) break;
        if (strncmp(tampon, "OUVRIR ", 7)) continue;
        int r = fs_ouvrir(p2, tampon + 7);
        explicit_bzero(tampon, sizeof tampon);
        if (r == -EACCES) {                           /* mauvais code : on ralentit les essais */
            if (echecs < 8) echecs++;
            sleep(1 << echecs);
            dire("refuse");
        } else if (r) { dire("erreur Ouverture impossible."); break; }
        else ok = 1;
    }
    if (ok) {
        F.uid = uid; F.gid = gid_de(uid);
        mkdir(mp, 0700);
        chown(mp, uid, -1);
        virt_init(mp);
        struct fuse_args args = FUSE_ARGS_INIT(0, NULL);
        fuse_opt_add_arg(&args, "coffre");
        fuse_opt_add_arg(&args, "-o");
        fuse_opt_add_arg(&args, "allow_other,default_permissions,nodev,nosuid,noexec,fsname=coffre,subtype=coffre");
        fusefs = fuse_new(&args, &ops, sizeof ops, NULL);
        fuse_opt_free_args(&args);
        if (!fusefs || fuse_mount(fusefs, mp)) { dire("erreur Montage impossible."); ok = 0; }
        else {
            CMD("umount", "-l", p1);
            pthread_create(&veilleur, NULL, veille, NULL);
            printf("ouvert %s\n", mp);
            fflush(stdout);
            fuse_loop(fusefs);                       /* sert le coffre jusqu'au démontage */
            boucle_finie = 1; fin = 1;
            if (write(sigp[1], "x", 1) < 0) {}
            pthread_join(veilleur, NULL);
            fuse_unmount(fusefs);
        }
        if (fusefs) fuse_destroy(fusefs);
    }
    fs_fermer();
    demonter();
    rmdir(mp);
    dire("ferme");
    nettoyer();
    return 0;

pas_une_cle:
    dire("erreur Lancez ce programme depuis une clé Coffre.");
    nettoyer();
    return 1;
}
