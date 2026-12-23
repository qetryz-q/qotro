/* Q'otro v1.3.0 — Standalone Programming Language (Unity Build Entrypoint) */

#include "q_common.h"
#include "q_gc.c"
#include "q_lexer.c"
#include "q_ast.h"
#include "q_parser.c"
#include "q_compiler.c"
#include "q_typecheck.c"
#include "q_runtime.c"
#include "q_vm.c"
#include "q_jit.c"
#include "q_thread.c"
#include "q_ffi.c"
#include "q_net.c"
#include "q_sys.c"
#include "q_zip.c"
#include "q_media.c"
#include "q_cv.c"
#include "q_tensor.c"
#include "q_bundle.c"
#include "q_lsp.c"
#include "q_pkg.c"
#include "q_fmt.c"

static int q_exec_source(QVM *vm, const char *path, const char *src_buf, size_t len, int compile_only) {
    int fid = q_register_source(vm, path, src_buf, len);
    QLexer lx;
    qlex_init(&lx, vm, src_buf, fid);
    QArena arena = { NULL };
    QParser ps;
    memset(&ps, 0, sizeof(ps));
    ps.vm = vm;
    ps.arena = &arena;
    ps.lx = &lx;
    qbundle_dir_of(path, ps.cur_dir, sizeof(ps.cur_dir));
    qparse_mark_linked(&ps, path);

    QAstList prog = qparse_program(&ps);

    QDiagList diags;
    memset(&diags, 0, sizeof(diags));
    q_typecheck_program(vm, &prog, &diags);
    if (diags.err_count > 0 || (compile_only && diags.warn_count > 0)) {
        qdiag_print_all(vm, &diags);
        if (diags.err_count > 0) {
            qarena_free(&arena);
            for (int i = 0; i < ps.linked_len; i++) free(ps.linked[i]);
            free(ps.linked);
            return 1;
        }
    }

    QObjClosure *cl = q_compile_program(vm, &prog, path);
    qarena_free(&arena);
    for (int i = 0; i < ps.linked_len; i++) free(ps.linked[i]);
    free(ps.linked);

    if (compile_only) {
        printf("OK: %s (0 errors, %d warning(s))\n", path, diags.warn_count);
        return 0;
    }

    q_vm_run_closure(vm, cl, 0, NULL);
    if (vm->has_err) {
        QObjStr *es = q_val_to_str(vm, vm->err_val, 0);
        const char *fname = (vm->cur_file_id >= 0 && vm->cur_file_id < vm->file_count)
                            ? vm->files[vm->cur_file_id].path : path;
        fprintf(stderr, "[%s:%d:%d] Uncaught fault: %s\n",
                fname, vm->cur_line > 0 ? vm->cur_line : 1, vm->cur_col > 0 ? vm->cur_col : 1, es->data);
        q_print_source_caret(vm, vm->cur_file_id, vm->cur_line, vm->cur_col);
        return 1;
    }
    return 0;
}

static int q_run_repl(int use_jit) {
    printf("Q'otro %s REPL (alien portal mode — type 'exit' to quit)\n", QOTRO_VERSION);
    QVM vm; q_vm_init(&vm);
    vm.use_jit = use_jit;
    vm.repl_mode = 1;

    char line[4096];
    char acc[32768];
    int acc_len = 0, bdepth = 0, pdepth = 0, kdepth = 0;
    while (1) {
        printf((bdepth > 0 || pdepth > 0 || kdepth > 0) ? "...    " : "q'~> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        if (bdepth == 0 && pdepth == 0 && kdepth == 0 &&
            (!strcmp(line, "exit\n") || !strcmp(line, "quit\n") || !strcmp(line, "exit") || !strcmp(line, "quit")))
            break;
        int ll = (int)strlen(line);
        if (acc_len + ll + 2 >= (int)sizeof(acc)) { acc_len = 0; bdepth = pdepth = kdepth = 0; continue; }
        memcpy(acc + acc_len, line, (size_t)ll);
        acc_len += ll;
        acc[acc_len] = '\0';

        int in_str = 0;
        for (int i = 0; i < ll; i++) {
            if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) in_str = !in_str;
            if (!in_str) {
                if (line[i] == ';' && line[i + 1] == ';') break;
                if (line[i] == '{') bdepth++; else if (line[i] == '}') bdepth--;
                else if (line[i] == '(') pdepth++; else if (line[i] == ')') pdepth--;
                else if (line[i] == '[') kdepth++; else if (line[i] == ']') kdepth--;
            }
        }
        if (bdepth > 0 || pdepth > 0 || kdepth > 0) continue;
        bdepth = pdepth = kdepth = 0;

        if (setjmp(vm.repl_jmp) == 0) {
            vm.has_err = 0;
            q_exec_source(&vm, "<repl>", acc, (size_t)acc_len, 0);
        } else {
            vm.has_err = 0;
            vm.frame_count = 0;
            vm.try_sp = 0;
            vm.sp = vm.stack;
            vm.pure_depth = 0;
        }
        acc_len = 0;
    }
    q_vm_free(&vm);
    return 0;
}

#ifdef _WIN32
static int run_win_update(const char *local_zip) {
    const char *tmp = getenv("TEMP");
    if (!tmp || !tmp[0]) tmp = ".";
    char ps_path[1024];
    snprintf(ps_path, sizeof(ps_path), "%s\\qotro_update.ps1", tmp);
    FILE *f = fopen(ps_path, "wb");
    if (!f) { fprintf(stderr, "error: cannot write updater script\n"); return 1; }
    static const char *ps_script =
        "param([string]$LocalZip = '')\r\n"
        "$ErrorActionPreference = 'Stop'\r\n"
        "$d = \"$env:LOCALAPPDATA\\qotro\"\r\n"
        "New-Item -ItemType Directory -Force -Path $d | Out-Null\r\n"
        "$zip = ''; $cleanup = $false\r\n"
        "if ($LocalZip -ne '' -and (Test-Path $LocalZip)) {\r\n"
        "    $zip = (Resolve-Path $LocalZip).Path\r\n"
        "} else {\r\n"
        "    $tmp = \"$env:TEMP\\qotro-latest.zip\"\r\n"
        "    if (Test-Path $tmp) { Remove-Item $tmp -Force }\r\n"
        "    $url = 'https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip'\r\n"
        "    Write-Host \"Downloading latest Q'otro release...\"\r\n"
        "    $ok = $false\r\n"
        "    try {\r\n"
        "        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12\r\n"
        "        $wc = New-Object System.Net.WebClient\r\n"
        "        $wc.Proxy = [System.Net.WebRequest]::GetSystemWebProxy()\r\n"
        "        $wc.Proxy.Credentials = [System.Net.CredentialCache]::DefaultNetworkCredentials\r\n"
        "        $wc.DownloadFile($url, $tmp)\r\n"
        "        if ((Test-Path $tmp) -and ((Get-Item $tmp).Length -gt 10000)) { $ok = $true }\r\n"
        "    } catch {}\r\n"
        "    if ($ok) { $zip = $tmp; $cleanup = $true } else {\r\n"
        "        $dl = Get-ChildItem \"$env:USERPROFILE\\Downloads\\qotro-windows*.zip\" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1\r\n"
        "        if ($dl) { $zip = $dl.FullName } else { Write-Host 'Download qotro-windows.zip from GitHub Releases'; exit 1 }\r\n"
        "    }\r\n"
        "}\r\n"
        "$exe = \"$d\\qotro.exe\"; $old = \"$d\\qotro.exe.old\"\r\n"
        "if (Test-Path $old) { Remove-Item $old -Force -ErrorAction SilentlyContinue }\r\n"
        "if (Test-Path $exe) { Move-Item $exe $old -Force }\r\n"
        "Expand-Archive -Path $zip -DestinationPath $d -Force\r\n"
        "if ($cleanup -and (Test-Path $zip)) { Remove-Item $zip -Force -ErrorAction SilentlyContinue }\r\n"
        "& \"$d\\qotro.exe\" --version\r\n";
    fwrite(ps_script, 1, strlen(ps_script), f);
    fclose(f);
    char cmd[2048];
    if (local_zip && local_zip[0])
        snprintf(cmd, sizeof(cmd), "powershell -NoProfile -ExecutionPolicy Bypass -File \"%s\" \"%s\"", ps_path, local_zip);
    else
        snprintf(cmd, sizeof(cmd), "powershell -NoProfile -ExecutionPolicy Bypass -File \"%s\"", ps_path);
    int rc = system(cmd);
    remove(ps_path);
    return rc;
}
#endif

int main(int argc, char **argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    {
        const char *la = getenv("LOCALAPPDATA");
        if (la && la[0]) {
            char oldp[1024];
            snprintf(oldp, sizeof(oldp), "%s\\qotro\\qotro.exe.old", la);
            remove(oldp);
        }
    }
#endif

    QVfs *vfs = q_load_embedded_vfs(argv[0]);
    if (vfs) {
        size_t mlen = 0;
        const unsigned char *mdata = q_vfs_lookup(vfs, "__main__.qo", &mlen);
        if (mdata) {
            QVM vm; q_vm_init(&vm);
            vm.vfs = vfs;
            vm.script_argc = argc - 1;
            vm.script_argv = argv + 1;
            int rc = q_exec_source(&vm, "__main__.qo", (const char *)mdata, mlen, 0);
            q_vm_free(&vm);
            return rc;
        }
    }

    if (argc >= 2 && !strcmp(argv[1], "lsp")) {
        return q_run_lsp();
    }
    if (argc >= 2 && !strcmp(argv[1], "build")) {
        if (argc < 3) { fprintf(stderr, "Usage: qotro build <app.qo> [-o output] [--asset file ...]\n"); return 1; }
        return q_cmd_build(argv[0], argc, argv);
    }
    if (argc >= 2 && !strcmp(argv[1], "pkg")) {
        return q_cmd_pkg(argc, argv);
    }
    if (argc >= 2 && !strcmp(argv[1], "fmt")) {
        return q_cmd_fmt(argc, argv);
    }
    if (argc >= 2 && (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-v"))) {
#if defined(__aarch64__)
        printf("Q'otro %s (aarch64 JIT)\n", QOTRO_VERSION);
#elif defined(__x86_64__) || defined(_M_X64)
        printf("Q'otro %s (x86_64 JIT)\n", QOTRO_VERSION);
#elif defined(_WIN32)
        printf("Q'otro %s (Windows VM)\n", QOTRO_VERSION);
#else
        printf("Q'otro %s (VM)\n", QOTRO_VERSION);
#endif
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "update")) {
#ifdef _WIN32
        return run_win_update(argc >= 3 ? argv[2] : NULL);
#else
        printf("Updating Q'otro from GitHub...\n");
        return system("curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh");
#endif
    }

    int use_jit = 1, jit_eager = 0, compile_only = 0, profile_mode = 0;
    const char *path = NULL;
    int path_idx = -1;
    for (int i = 1; i < argc; i++) {
        if (!path && !strcmp(argv[i], "--jit")) { use_jit = 1; jit_eager = 1; }
        else if (!path && !strcmp(argv[i], "--vm")) { use_jit = 0; jit_eager = 0; }
        else if (!path && !strcmp(argv[i], "check")) compile_only = 1;
        else if (!path && !strcmp(argv[i], "profile")) profile_mode = 1;
        else if (!path && !strcmp(argv[i], "--repl")) return q_run_repl(use_jit);
        else if (!path) { path = argv[i]; path_idx = i; }
    }
    if (!path) {
        if (argc == 1) return q_run_repl(use_jit);
        fprintf(stderr, "Usage: %s [--vm|--jit] <file.qo> [args...] | check <file.qo> | profile <file.qo> | build <file.qo> [-o out] [--asset f] | pkg <init|add|install|list|remove> | fmt [--check] <file.qo> | lsp | --repl | update | --version\n", argv[0]);
        return 1;
    }

    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return 1; }
    char *buf = (char *)malloc((size_t)sz + 1);
    size_t nr = fread(buf, 1, (size_t)sz, f);
    buf[nr] = '\0';
    fclose(f);

    QVM vm; q_vm_init(&vm);
    vm.use_jit = use_jit;
    vm.jit_eager = jit_eager;
    vm.profile_mode = profile_mode;
    if (path_idx >= 0 && path_idx + 1 < argc) {
        vm.script_argc = argc - (path_idx + 1);
        vm.script_argv = &argv[path_idx + 1];
    }
    int rc = q_exec_source(&vm, path, buf, nr, compile_only);
    if (profile_mode && rc == 0) q_print_profile_report(&vm);
    q_vm_free(&vm);
    free(buf);
    return rc;
}
