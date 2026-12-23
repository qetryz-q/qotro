/* ===== PACKAGE MANAGER: qotro pkg (qotro.toml + GitHub / local path) ===== */

#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define qpkg_mkdir(p) _mkdir(p)
#else
#include <dirent.h>
#define qpkg_mkdir(p) mkdir(p, 0755)
#endif

typedef struct {
    char name[128];
    char spec[512];
} QPkgDep;

typedef struct {
    char name[128];
    char version[64];
    QPkgDep deps[64];
    int dep_count;
} QPkgManifest;

static void qpkg_trim(char *s) {
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
}

static void qpkg_unquote(char *s) {
    qpkg_trim(s);
    size_t n = strlen(s);
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') || (s[0] == '\'' && s[n - 1] == '\''))) {
        memmove(s, s + 1, n - 2);
        s[n - 2] = '\0';
    }
}

static int qpkg_parse_toml(const char *path, QPkgManifest *m) {
    memset(m, 0, sizeof(*m));
    snprintf(m->name, sizeof(m->name), "app");
    snprintf(m->version, sizeof(m->version), "0.1.0");
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[1024];
    int section = 0; /* 0=none, 1=package, 2=dependencies */
    while (fgets(line, sizeof(line), f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        qpkg_trim(line);
        if (!line[0]) continue;
        if (line[0] == '[') {
            if (!strcmp(line, "[package]")) section = 1;
            else if (!strcmp(line, "[dependencies]")) section = 2;
            else section = 0;
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char k[256], v[512];
        snprintf(k, sizeof(k), "%.255s", line);
        snprintf(v, sizeof(v), "%s", eq + 1);
        qpkg_trim(k);
        qpkg_unquote(v);
        if (section == 1) {
            if (!strcmp(k, "name")) snprintf(m->name, sizeof(m->name), "%s", v);
            else if (!strcmp(k, "version")) snprintf(m->version, sizeof(m->version), "%s", v);
        } else if (section == 2 && m->dep_count < 64 && k[0] && v[0]) {
            snprintf(m->deps[m->dep_count].name, sizeof(m->deps[0].name), "%.127s", k);
            snprintf(m->deps[m->dep_count].spec, sizeof(m->deps[0].spec), "%s", v);
            m->dep_count++;
        }
    }
    fclose(f);
    return 1;
}

static int qpkg_write_toml(const char *path, const QPkgManifest *m) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "[package]\n");
    fprintf(f, "name = \"%s\"\n", m->name);
    fprintf(f, "version = \"%s\"\n\n", m->version);
    fprintf(f, "[dependencies]\n");
    for (int i = 0; i < m->dep_count; i++) {
        fprintf(f, "%s = \"%s\"\n", m->deps[i].name, m->deps[i].spec);
    }
    fclose(f);
    return 1;
}

static int qpkg_copy_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return 0;
    FILE *out = fopen(dst, "wb");
    if (!out) { fclose(in); return 0; }
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    return 1;
}

static int qpkg_copy_tree(const char *src, const char *dst) {
    struct stat st;
    if (stat(src, &st) != 0) return 0;
#ifndef _WIN32
    if (S_ISDIR(st.st_mode)) {
        qpkg_mkdir(dst);
        DIR *d = opendir(src);
        if (!d) return 0;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..") || !strcmp(ent->d_name, ".git"))
                continue;
            char sp[1024], dp[1024];
            snprintf(sp, sizeof(sp), "%s/%s", src, ent->d_name);
            snprintf(dp, sizeof(dp), "%s/%s", dst, ent->d_name);
            qpkg_copy_tree(sp, dp);
        }
        closedir(d);
        return 1;
    }
    return qpkg_copy_file(src, dst);
#else
    if (st.st_mode & _S_IFDIR) {
        qpkg_mkdir(dst);
        char cmd[2048];
        snprintf(cmd, sizeof(cmd), "xcopy /E /I /Y /Q \"%s\" \"%s\" >nul 2>&1", src, dst);
        return system(cmd) == 0;
    }
    return qpkg_copy_file(src, dst);
#endif
}

static void qpkg_rm_dir(const char *path) {
    char cmd[1024];
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd), "rmdir /S /Q \"%s\" >nul 2>&1", path);
#else
    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\" >/dev/null 2>&1", path);
#endif
    (void)system(cmd);
}

static void qpkg_infer_name(const char *spec, char *out, size_t cap) {
    const char *s = spec;
    if (!strncmp(s, "github:", 7)) s += 7;
    else if (!strncmp(s, "path:", 5)) s += 5;
    else if (!strncmp(s, "https://github.com/", 19)) s += 19;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", s);
    char *at = strchr(tmp, '@');
    if (at) *at = '\0';
    size_t n = strlen(tmp);
    while (n > 0 && (tmp[n - 1] == '/' || tmp[n - 1] == '\\')) tmp[--n] = '\0';
    if (n > 4 && !strcmp(tmp + n - 4, ".git")) tmp[n - 4] = '\0';
    char *sl = strrchr(tmp, '/');
    char *bs = strrchr(tmp, '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
    const char *base = sl ? sl + 1 : tmp;
    snprintf(out, cap, "%s", base[0] ? base : "pkg");
}

static int qpkg_install_one(const char *name, const char *spec) {
    qpkg_mkdir("qotro_modules");
    char dest[512];
    snprintf(dest, sizeof(dest), "qotro_modules/%s", name);
    qpkg_rm_dir(dest);

    if (!strncmp(spec, "path:", 5)) {
        const char *src = spec + 5;
        if (!qpkg_copy_tree(src, dest)) {
            fprintf(stderr, "pkg: failed to copy local package '%s' from '%s'\n", name, src);
            return 0;
        }
        printf("  installed %s (from %s)\n", name, src);
        return 1;
    }

    char repo[384], ref[128];
    ref[0] = '\0';
    const char *s = spec;
    if (!strncmp(s, "github:", 7)) s += 7;
    else if (!strncmp(s, "https://github.com/", 19)) s += 19;
    snprintf(repo, sizeof(repo), "%s", s);
    char *at = strchr(repo, '@');
    if (at) {
        *at = '\0';
        snprintf(ref, sizeof(ref), "%s", at + 1);
    }

    char url[512];
    if (!strncmp(spec, "http://", 7) || !strncmp(spec, "https://", 8)) {
        snprintf(url, sizeof(url), "%s", spec);
        char *uat = strchr(url, '@');
        if (uat) *uat = '\0';
    } else {
        snprintf(url, sizeof(url), "https://github.com/%s.git", repo);
    }

    char cmd[2048];
    if (ref[0]) {
        snprintf(cmd, sizeof(cmd), "git clone --depth 1 --branch \"%s\" \"%s\" \"%s\"", ref, url, dest);
    } else {
        snprintf(cmd, sizeof(cmd), "git clone --depth 1 \"%s\" \"%s\"", url, dest);
    }
    int rc = system(cmd);
    if (rc != 0) {
        fprintf(stderr, "pkg: failed to install '%s' from '%s'\n", name, url);
        return 0;
    }
    printf("  installed %s (%s)\n", name, spec);
    return 1;
}

static int q_cmd_pkg(int argc, char **argv) {
    if (argc < 3) {
        printf("Usage: qotro pkg <init [name] | add <spec> [name] | install | list | remove <name>>\n");
        return 0;
    }
    const char *sub = argv[2];
    if (!strcmp(sub, "init")) {
        QPkgManifest m;
        memset(&m, 0, sizeof(m));
        snprintf(m.name, sizeof(m.name), "%s", argc >= 4 ? argv[3] : "my-app");
        snprintf(m.version, sizeof(m.version), "0.1.0");
        if (!qpkg_write_toml("qotro.toml", &m)) {
            fprintf(stderr, "pkg: failed to write qotro.toml\n");
            return 1;
        }
        qpkg_mkdir("qotro_modules");
        printf("Initialized Q'otro package '%s' (qotro.toml)\n", m.name);
        return 0;
    }
    if (!strcmp(sub, "add")) {
        if (argc < 4) {
            fprintf(stderr, "Usage: qotro pkg add <user/repo[@ref] | path:./dir> [alias]\n");
            return 1;
        }
        const char *spec = argv[3];
        char name[128];
        if (argc >= 5) snprintf(name, sizeof(name), "%s", argv[4]);
        else qpkg_infer_name(spec, name, sizeof(name));

        QPkgManifest m;
        if (!qpkg_parse_toml("qotro.toml", &m)) {
            snprintf(m.name, sizeof(m.name), "my-app");
            snprintf(m.version, sizeof(m.version), "0.1.0");
        }
        int found = 0;
        for (int i = 0; i < m.dep_count; i++) {
            if (!strcmp(m.deps[i].name, name)) {
                snprintf(m.deps[i].spec, sizeof(m.deps[i].spec), "%s", spec);
                found = 1;
                break;
            }
        }
        if (!found && m.dep_count < 64) {
            snprintf(m.deps[m.dep_count].name, sizeof(m.deps[0].name), "%s", name);
            snprintf(m.deps[m.dep_count].spec, sizeof(m.deps[0].spec), "%s", spec);
            m.dep_count++;
        }
        if (!qpkg_install_one(name, spec)) return 1;
        qpkg_write_toml("qotro.toml", &m);
        return 0;
    }
    if (!strcmp(sub, "install")) {
        QPkgManifest m;
        if (!qpkg_parse_toml("qotro.toml", &m)) {
            fprintf(stderr, "pkg: qotro.toml not found (run 'qotro pkg init')\n");
            return 1;
        }
        printf("Installing %d package(s) for %s %s...\n", m.dep_count, m.name, m.version);
        int ok = 1;
        for (int i = 0; i < m.dep_count; i++) {
            if (!qpkg_install_one(m.deps[i].name, m.deps[i].spec)) ok = 0;
        }
        return ok ? 0 : 1;
    }
    if (!strcmp(sub, "list")) {
        QPkgManifest m;
        if (!qpkg_parse_toml("qotro.toml", &m)) {
            fprintf(stderr, "pkg: qotro.toml not found\n");
            return 1;
        }
        printf("%s %s (%d dependencies)\n", m.name, m.version, m.dep_count);
        for (int i = 0; i < m.dep_count; i++) {
            printf("  %s = %s\n", m.deps[i].name, m.deps[i].spec);
        }
        return 0;
    }
    if (!strcmp(sub, "remove") || !strcmp(sub, "rm")) {
        if (argc < 4) { fprintf(stderr, "Usage: qotro pkg remove <name>\n"); return 1; }
        const char *name = argv[3];
        QPkgManifest m;
        if (!qpkg_parse_toml("qotro.toml", &m)) return 1;
        int w = 0, removed = 0;
        for (int i = 0; i < m.dep_count; i++) {
            if (!strcmp(m.deps[i].name, name)) { removed = 1; continue; }
            m.deps[w++] = m.deps[i];
        }
        m.dep_count = w;
        qpkg_write_toml("qotro.toml", &m);
        char dest[512];
        snprintf(dest, sizeof(dest), "qotro_modules/%s", name);
        qpkg_rm_dir(dest);
        printf(removed ? "Removed package '%s'\n" : "Package '%s' not found in qotro.toml\n", name);
        return 0;
    }
    fprintf(stderr, "pkg: unknown subcommand '%s'\n", sub);
    return 1;
}
