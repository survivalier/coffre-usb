#define _GNU_SOURCE
#include <ctype.h>
#include <stdarg.h>
#include <time.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* Dossier des outils embarqués (vide : outils du système, côté création) */
static char outils[256];

static void executer(char *const argv[]) {
    char ld[320], lib[320], bin[384], *a[32];
    int i = 0, j;
    snprintf(bin, sizeof bin, "%s/bin/%s", outils, argv[0]);
    if (outils[0] && !access(bin, X_OK)) {
        /* chargeur et bibliothèques embarqués, indépendants du PC */
        snprintf(ld, sizeof ld, "%s/lib/ld-linux-x86-64.so.2", outils);
        snprintf(lib, sizeof lib, "%s/lib", outils);
        a[i++] = ld; a[i++] = "--library-path"; a[i++] = lib; a[i++] = bin;
        for (j = 1; argv[j] && i < 31; j++) a[i++] = argv[j];
        a[i] = NULL;
        execv(ld, a);
    } else execvp(argv[0], argv);
}

/* Journal (activé par coffre-creer) : fichier + terminal. Le code n'y passe jamais. */
static FILE *fjournal;
static void noter(const char *format, ...) {
    if (!fjournal) return;
    char ligne[4096], heure[16];
    time_t t = time(NULL);
    va_list ap;
    va_start(ap, format);
    vsnprintf(ligne, sizeof ligne, format, ap);
    va_end(ap);
    strftime(heure, sizeof heure, "%H:%M:%S", localtime(&t));
    fprintf(fjournal, "%s %s\n", heure, ligne);
    fprintf(stderr, "%s %s\n", heure, ligne);
    fflush(fjournal);
}

/* dernier message d’erreur d’une commande dont on ne lit pas la sortie */
static char journal[1024];

/* Exécute une commande sans shell. data : envoyé sur stdin. out : reçoit stdout. */
static int lancer(char *const argv[], const char *data, char *out, size_t taille) {
    int e[2], s[2], st;
    if (pipe(e) || pipe(s)) return -1;
    pid_t p = fork();
    if (p < 0) return -1;
    if (p == 0) {
        dup2(e[0], 0); dup2(s[1], 1);
        if (!out) dup2(s[1], 2);
        close(e[0]); close(e[1]); close(s[0]); close(s[1]);
        executer(argv);
        perror(argv[0]);                          /* commande introuvable */
        _exit(127);
    }
    close(e[0]); close(s[1]);
    if (data && write(e[1], data, strlen(data)) < 0) perror("write");
    close(e[1]);
    char tmp[512]; size_t n = 0; ssize_t r;
    size_t j = 0;
    while ((r = read(s[0], tmp, sizeof tmp)) > 0) {
        if (out) {
            if (n + r < taille) { memcpy(out + n, tmp, r); n += r; }
        } else {                                  /* garde la fin du message */
            size_t m = r, max = sizeof journal - 1;
            if (j + m > max) { size_t trop = j + m - max; memmove(journal, journal + trop, j - trop); j -= trop; }
            memcpy(journal + j, tmp, m); j += m;
        }
    }
    if (out) out[n] = 0;
    else journal[j] = 0;
    close(s[0]);
    waitpid(p, &st, 0);
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    if (fjournal && (!out || code)) {
        char cmd[768] = "";
        for (int i = 0; argv[i]; i++)
            snprintf(cmd + strlen(cmd), sizeof cmd - strlen(cmd), "%s ", argv[i]);
        noter("$ %s-> code %d%s%s", cmd, code, !out && *journal ? "\n" : "", out ? "" : journal);
    }
    return code;
}
#define CMD(...) lancer((char *[]){__VA_ARGS__, NULL}, NULL, NULL, 0)
#define LIRE(o, ...) lancer((char *[]){__VA_ARGS__, NULL}, NULL, o, sizeof o)

/* n-ième ligne (0 = le disque lui-même) de lsblk */
static int partition(char *disque, int n, char *res, size_t taille) {
    char o[2048], *l;
    if (LIRE(o, "lsblk", "-lnpo", "NAME", disque)) return 0;
    for (l = strtok(o, "\n"); l && n; n--) l = strtok(NULL, "\n");
    if (!l) return 0;
    snprintf(res, taille, "%s", l);
    return 1;
}
