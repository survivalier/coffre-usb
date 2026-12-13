#include "commun.h"
#include "coffrefs.h"

#define JOURNAL "/var/log/coffre-creer.log"
static void etape(int pct, const char *m) { noter("== %s", m); printf("%d|%s\n", pct, m); fflush(stdout); }
static void echec(const char *m) {
    for (char *c = journal; *c; c++) if (*c == '\n') *c = ' ';
    noter("ÉCHEC : %s %s", m, journal);
    printf("Échec : %s%s%s (journal : " JOURNAL ")\n", m, *journal ? " — " : "", journal);
    exit(1);
}
#define OK(x, m) do { if (x) echec(m); } while (0)

/* clé USB qui ne porte pas le système */
static int cle_valide(char *d) {
    char o[2048], t[32], *l;
    if (LIRE(t, "lsblk", "-dno", "TRAN", d) || strncmp(t, "usb", 3)) return 0;
    if (LIRE(t, "lsblk", "-dno", "TYPE", d) || strncmp(t, "disk", 4)) return 0;
    if (LIRE(o, "lsblk", "-lnpo", "MOUNTPOINTS", d)) return 0;
    for (l = strtok(o, "\n"); l; l = strtok(NULL, "\n"))
        if (!strcmp(l, "/") || !strncmp(l, "/boot", 5) || !strcmp(l, "/home") || !strcmp(l, "[SWAP]")) return 0;
    return 1;
}

static void lister(void) {
    char o[4096], d[80], *l, *s = NULL;
    if (LIRE(o, "lsblk", "-dnpo", "NAME")) return;
    for (l = strtok_r(o, "\n", &s); l; l = strtok_r(NULL, "\n", &s)) {
        char info[256];
        snprintf(d, sizeof d, "%s", l);
        if (!cle_valide(d) || LIRE(info, "lsblk", "-dno", "SIZE,MODEL", d)) continue;
        printf("%s\t%s", d, info);
    }
}

int main(int argc, char **argv) {
    if (geteuid()) echec("droits administrateur requis");
    if (argc == 2 && !strcmp(argv[1], "lister")) { lister(); return 0; }
    if (argc != 5 || strcmp(argv[1], "creer")) echec("usage : creer DISQUE LANCEUR 0|1");
    char *disque = argv[2], *appimage = argv[3], code[40] = {0};
    if (!fgets(code, sizeof code, stdin)) echec("code manquant");
    code[strcspn(code, "\n")] = 0;
    size_t lg = strlen(code);
    if (lg < 8 || lg > 32 || strspn(code, "0123456789") != lg) echec("code : 8 à 32 chiffres");
    if (!cle_valide(disque)) echec("ce disque n'est pas une clé USB utilisable");
    if (access(appimage, R_OK)) echec("lanceur absent, exécutez ./build.sh");

    fjournal = fopen(JOURNAL, "w");
    if (fjournal) fchmod(fileno(fjournal), 0644);
    noter("coffre-creer v2 : disque %s, lanceur %s", disque, appimage);
    char etat[2048];
    if (!LIRE(etat, "lsblk", "-o", "NAME,SIZE,TYPE,FSTYPE,RO,MOUNTPOINTS", disque)) noter("état de départ :\n%s", etat);

    etape(5, "Démontage…");
    char p[80], p1[80], p2[80];
    for (int i = 0; partition(disque, i, p, sizeof p); i++) CMD("umount", p);
    if (!strcmp(argv[4], "1")) {
        etape(10, "Effacement complet (long)…");
        OK(CMD("blkdiscard", "-z", "-f", disque), "effacement");
    }

    etape(25, "Préparation du lanceur…");
    char tmp[] = "/var/tmp/creer.XXXXXX", racine[64], cible[80], image[64];
    if (!mkdtemp(tmp)) echec("dossier temporaire");
    snprintf(racine, sizeof racine, "%s/racine", tmp);
    snprintf(cible, sizeof cible, "%s/Coffre", racine);
    snprintf(image, sizeof image, "%s/p1.img", tmp);
    OK(mkdir(racine, 0755), "dossier");
    OK(CMD("install", "-m", "0555", appimage, cible), "copie");
    OK(CMD("mksquashfs", racine, image, "-all-root", "-noappend", "-quiet", "-no-progress"), "mksquashfs");
    struct stat st;
    OK(stat(image, &st), "image");

    etape(45, "Partitionnement…");
    char plan[128];
    snprintf(plan, sizeof plan, "label: gpt\nsize=%lldMiB, name=LANCEUR\nname=DONNEES\n",
             (long long)st.st_size / 1048576 + 16);
    OK(CMD("wipefs", "-a", disque), "wipefs");
    char *const sf[] = {"sfdisk", "--wipe", "always", "--wipe-partitions", "always", disque, NULL};
    noter("plan :\n%s", plan);
    if (lancer(sf, plan, NULL, 0)) {
        char msg[1024];
        snprintf(msg, sizeof msg, "%s", journal);           /* conserve la cause */
        if (!LIRE(etat, "lsblk", "-o", "NAME,SIZE,TYPE,FSTYPE,RO,MOUNTPOINTS", disque)) noter("état à l'échec :\n%s", etat);
        snprintf(journal, sizeof journal, "%s", msg);
        echec("partitionnement");
    }
    CMD("udevadm", "settle");
    if (!partition(disque, 1, p1, sizeof p1) || !partition(disque, 2, p2, sizeof p2)) echec("partitions introuvables");

    etape(55, "Écriture du lanceur…");
    char de[96], vers[96];
    snprintf(de, sizeof de, "if=%s", image);
    snprintf(vers, sizeof vers, "of=%s", p1);
    OK(CMD("dd", de, vers, "bs=4M", "conv=fsync", "status=none"), "écriture");
    CMD("rm", "-rf", tmp);

    etape(70, "Création du système de fichiers chiffré…");
    int rf = fs_format(p2, code);
    explicit_bzero(code, sizeof code);
    if (rf) { snprintf(journal, sizeof journal, "%s", strerror(-rf)); echec("formatage"); }
    sync();
    etape(100, "Clé prête. Vous pouvez la retirer.");
    return 0;
}
