#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <ctype.h>
#include <setjmp.h>
#include <readline/readline.h>
#include <readline/history.h>

#ifdef USE_POSIX_SPAWN
#include <spawn.h>
extern char **environ;
#endif

#define MAX_LINE 4096
#define MAX_ARGS 128
#define MAX_CMDS 32
#define MAX_JOBS 64

typedef enum {
    JOB_UNUSED = 0,
    JOB_RUNNING,
    JOB_STOPPED,
    JOB_DONE
} JobState;

typedef struct {
    int id;
    pid_t pgid;
    char command[MAX_LINE];
    JobState state;
    int num_procs;
    int active_procs;
} Job;

typedef struct {
    char *args[MAX_ARGS];
    char *in_file;
    char *out_file;
    int append_out;
} SubCommand;

typedef struct {
    SubCommand cmds[MAX_CMDS];
    int num_cmds;
    int background;
} Pipeline;

static Job jobs[MAX_JOBS];
static pid_t shell_pgid;
static int is_interactive = 0;
static volatile sig_atomic_t bg_status_changed = 0;

static sigjmp_buf prompt_jmp;
static volatile sig_atomic_t can_jump = 0;

void sigint_prompt_handler(int sig) {
    (void)sig;
    if (can_jump) {
        can_jump = 0;
        rl_cleanup_after_signal();
        siglongjmp(prompt_jmp, 1);
    }
}

// --- GERENCIAMENTO DA TABELA DE JOBS ---

int add_job(pid_t pgid, const char *cmd, JobState state, int num_procs) {
    int max_id = 0;
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].state != JOB_UNUSED && jobs[i].id > max_id) {
            max_id = jobs[i].id;
        }
    }
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].state == JOB_UNUSED) {
            jobs[i].id = max_id + 1;
            jobs[i].pgid = pgid;
            strncpy(jobs[i].command, cmd, MAX_LINE - 1);
            jobs[i].command[MAX_LINE - 1] = '\0';
            jobs[i].state = state;
            jobs[i].num_procs = num_procs;
            jobs[i].active_procs = num_procs;
            return i;
        }
    }
    return -1;
}

int find_job_by_id(int job_id) {
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].state != JOB_UNUSED && jobs[i].id == job_id) {
            return i;
        }
    }
    return -1;
}

int find_most_recent_job(int only_stopped) {
    int best_idx = -1;
    int max_id = -1;
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].state == JOB_UNUSED || jobs[i].state == JOB_DONE) continue;
        if (only_stopped && jobs[i].state != JOB_STOPPED) continue;
        if (jobs[i].id > max_id) {
            max_id = jobs[i].id;
            best_idx = i;
        }
    }
    return best_idx;
}

void notify_and_clean_done_jobs(void) {
    sigset_t mask, prev;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigprocmask(SIG_BLOCK, &mask, &prev);

    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].state == JOB_DONE) {
            if (is_interactive) {
                printf("[%d]+  Done                    %s\n", jobs[i].id, jobs[i].command);
            }
            jobs[i].state = JOB_UNUSED;
        }
    }
    bg_status_changed = 0;

    sigprocmask(SIG_SETMASK, &prev, NULL);
}

// --- TRATAMENTO DE SINAIS (SIGCHLD) ---

void sigchld_handler(int sig) {
    (void)sig;
    int saved_errno = errno;
    int status;
    pid_t pid;

    while ((pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED)) > 0) {
        pid_t pgid = getpgid(pid);
        for (int i = 0; i < MAX_JOBS; i++) {
            if (jobs[i].state == JOB_UNUSED) continue;
            if (jobs[i].pgid == pgid || jobs[i].pgid == pid) {
                if (WIFSTOPPED(status)) {
                    jobs[i].state = JOB_STOPPED;
                } else if (WIFCONTINUED(status)) {
                    jobs[i].state = JOB_RUNNING;
                } else if (WIFEXITED(status) || WIFSIGNALED(status)) {
                    jobs[i].active_procs--;
                    if (jobs[i].active_procs <= 0) {
                        jobs[i].state = JOB_DONE;
                        bg_status_changed = 1;
                    }
                }
                break;
            }
        }
    }
    errno = saved_errno;
}

void init_shell(int allow_interactive) {
    is_interactive = allow_interactive && isatty(STDIN_FILENO);
    if (is_interactive) {
        while (tcgetpgrp(STDIN_FILENO) != (shell_pgid = getpgrp())) {
            kill(-shell_pgid, SIGTTIN);
        }

        struct sigaction sa_int;
        sa_int.sa_handler = sigint_prompt_handler;
        sigemptyset(&sa_int.sa_mask);
        sa_int.sa_flags = 0;
        sigaction(SIGINT, &sa_int, NULL);

        signal(SIGQUIT, SIG_IGN);
        signal(SIGTSTP, SIG_IGN);
        signal(SIGTTIN, SIG_IGN);
        signal(SIGTTOU, SIG_IGN);

        shell_pgid = getpid();
        if (setpgid(shell_pgid, shell_pgid) < 0 && errno != EPERM) {
            perror("setpgid shell");
        }
        tcsetpgrp(STDIN_FILENO, shell_pgid);
    }

    struct sigaction sa;
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    if (sigaction(SIGCHLD, &sa, NULL) < 0) {
        perror("sigaction SIGCHLD");
        exit(1);
    }
}

// --- PARSER DE LINHA DE COMANDO ---

int parse_pipeline(char *line, Pipeline *pl) {
    memset(pl, 0, sizeof(Pipeline));

    char *tokens[MAX_ARGS * MAX_CMDS];
    int ntok = 0;
    char *p = line;

    while (*p != '\0') {
        while (isspace((unsigned char)*p)) p++;
        if (*p == '\0' || *p == '#') break;

        if (*p == '|' || *p == '<' || *p == '&') {
            char *tok = malloc(2);
            tok[0] = *p;
            tok[1] = '\0';
            tokens[ntok++] = tok;
            p++;
        } else if (*p == '>') {
            if (*(p + 1) == '>') {
                tokens[ntok++] = strdup(">>");
                p += 2;
            } else {
                tokens[ntok++] = strdup(">");
                p++;
            }
        } else {
            char buf[MAX_LINE];
            int b = 0;
            while (*p != '\0' && !isspace((unsigned char)*p) &&
                   *p != '|' && *p != '<' && *p != '>' && *p != '&') {
                if (*p == '"' || *p == '\'') {
                    char quote = *p++;
                    while (*p != '\0' && *p != quote) {
                        buf[b++] = *p++;
                    }
                    if (*p == quote) p++;
                } else {
                    buf[b++] = *p++;
                }
            }
            buf[b] = '\0';
            tokens[ntok++] = strdup(buf);
        }
    }

    if (ntok == 0) return 0;

    if (strcmp(tokens[ntok - 1], "&") == 0) {
        pl->background = 1;
        free(tokens[ntok - 1]);
        ntok--;
    }

    if (ntok == 0) return 0;

    int cmd_idx = 0;
    int arg_idx = 0;

    for (int i = 0; i < ntok; i++) {
        if (strcmp(tokens[i], "|") == 0) {
            pl->cmds[cmd_idx].args[arg_idx] = NULL;
            cmd_idx++;
            arg_idx = 0;
            free(tokens[i]);
            if (cmd_idx >= MAX_CMDS) break;
        } else if (strcmp(tokens[i], "<") == 0) {
            free(tokens[i]);
            if (i + 1 < ntok) {
                pl->cmds[cmd_idx].in_file = tokens[++i];
            }
        } else if (strcmp(tokens[i], ">") == 0) {
            free(tokens[i]);
            if (i + 1 < ntok) {
                pl->cmds[cmd_idx].out_file = tokens[++i];
                pl->cmds[cmd_idx].append_out = 0;
            }
        } else if (strcmp(tokens[i], ">>") == 0) {
            free(tokens[i]);
            if (i + 1 < ntok) {
                pl->cmds[cmd_idx].out_file = tokens[++i];
                pl->cmds[cmd_idx].append_out = 1;
            }
        } else {
            pl->cmds[cmd_idx].args[arg_idx++] = tokens[i];
        }
    }
    pl->cmds[cmd_idx].args[arg_idx] = NULL;
    pl->num_cmds = cmd_idx + 1;
    return 1;
}

void free_pipeline(Pipeline *pl) {
    for (int c = 0; c < pl->num_cmds; c++) {
        for (int a = 0; pl->cmds[c].args[a] != NULL; a++) {
            free(pl->cmds[c].args[a]);
        }
        free(pl->cmds[c].in_file);
        free(pl->cmds[c].out_file);
    }
}

// --- SINCRONIZAÇÃO FOREGROUND ---

void wait_for_foreground(int job_idx, sigset_t *prev_mask) {
    pid_t pgid = jobs[job_idx].pgid;
    int killed_by_sigint = 0;

    while (jobs[job_idx].state == JOB_RUNNING && jobs[job_idx].active_procs > 0) {
        int status;
        pid_t wpid = waitpid(-pgid, &status, WUNTRACED);
        if (wpid < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (WIFSTOPPED(status)) {
            jobs[job_idx].state = JOB_STOPPED;
            if (is_interactive) {
                printf("\n[%d]+  Stopped                 %s\n",
                       jobs[job_idx].id, jobs[job_idx].command);
            }
            break;
        } else if (WIFEXITED(status) || WIFSIGNALED(status)) {
            if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT) {
                killed_by_sigint = 1;
            }
            jobs[job_idx].active_procs--;
            if (jobs[job_idx].active_procs <= 0) {
                jobs[job_idx].state = JOB_UNUSED;
            }
        }
    }

    if (is_interactive) {
        if (killed_by_sigint) {
            printf("\n");
        }
        tcsetpgrp(STDIN_FILENO, shell_pgid);
    }
    sigprocmask(SIG_SETMASK, prev_mask, NULL);
}

// --- COMANDOS EMBUTIDOS (BUILT-INS) ---

int handle_builtin(Pipeline *pl) {
    if (pl->num_cmds != 1 || pl->cmds[0].args[0] == NULL) return 0;

    char **args = pl->cmds[0].args;

    if (strcmp(args[0], "exit") == 0) {
        free_pipeline(pl);
        exit(0);
    }

    if (strcmp(args[0], "cd") == 0) {
        const char *target = args[1] ? args[1] : getenv("HOME");
        if (!target || chdir(target) != 0) {
            perror("cd");
        }
        return 1;
    }

    if (strcmp(args[0], "jobs") == 0) {
        sigset_t mask, prev;
        sigemptyset(&mask);
        sigaddset(&mask, SIGCHLD);
        sigprocmask(SIG_BLOCK, &mask, &prev);

        for (int i = 0; i < MAX_JOBS; i++) {
            if (jobs[i].state != JOB_UNUSED) {
                const char *st = (jobs[i].state == JOB_RUNNING) ? "Running" :
                                 (jobs[i].state == JOB_STOPPED) ? "Stopped" : "Done";
                printf("[%d]   %-23s %s\n", jobs[i].id, st, jobs[i].command);
                if (jobs[i].state == JOB_DONE) {
                    jobs[i].state = JOB_UNUSED;
                }
            }
        }
        sigprocmask(SIG_SETMASK, &prev, NULL);
        return 1;
    }

    if (strcmp(args[0], "fg") == 0 || strcmp(args[0], "bg") == 0) {
        int is_fg = (strcmp(args[0], "fg") == 0);
        sigset_t mask, prev;
        sigemptyset(&mask);
        sigaddset(&mask, SIGCHLD);
        sigprocmask(SIG_BLOCK, &mask, &prev);

        int idx = -1;
        if (args[1] != NULL) {
            int jid = (args[1][0] == '%') ? atoi(args[1] + 1) : atoi(args[1]);
            idx = find_job_by_id(jid);
        } else {
            idx = find_most_recent_job(!is_fg);
        }

        if (idx < 0) {
            fprintf(stderr, "%s: job não encontrado\n", args[0]);
            sigprocmask(SIG_SETMASK, &prev, NULL);
            return 1;
        }

        jobs[idx].state = JOB_RUNNING;
        if (is_fg) {
            printf("%s\n", jobs[idx].command);
            if (is_interactive) {
                tcsetpgrp(STDIN_FILENO, jobs[idx].pgid);
            }
            kill(-jobs[idx].pgid, SIGCONT);
            wait_for_foreground(idx, &prev);
        } else {
            printf("[%d]+ %s &\n", jobs[idx].id, jobs[idx].command);
            kill(-jobs[idx].pgid, SIGCONT);
            sigprocmask(SIG_SETMASK, &prev, NULL);
        }
        return 1;
    }

    return 0;
}

// --- EXECUÇÃO DE PIPELINES E COMANDOS EXTERNOS ---

void execute_pipeline(Pipeline *pl, const char *raw_line) {
    if (pl->num_cmds == 0 || pl->cmds[0].args[0] == NULL) return;

    if (handle_builtin(pl)) return;

    sigset_t mask, prev_mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigprocmask(SIG_BLOCK, &mask, &prev_mask);

#ifdef USE_POSIX_SPAWN
    if (pl->num_cmds == 1) {
        SubCommand *sc = &pl->cmds[0];
        posix_spawn_file_actions_t actions;
        posix_spawnattr_t attr;
        posix_spawn_file_actions_init(&actions);
        posix_spawnattr_init(&attr);

        if (sc->in_file) {
            posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, sc->in_file, O_RDONLY, 0);
        }
        if (sc->out_file) {
            int flags = O_WRONLY | O_CREAT | (sc->append_out ? O_APPEND : O_TRUNC);
            posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, sc->out_file, flags, 0644);
        }

        short spawn_flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETPGROUP;
        sigset_t default_sigs;
        sigemptyset(&default_sigs);
        sigaddset(&default_sigs, SIGINT);
        sigaddset(&default_sigs, SIGQUIT);
        sigaddset(&default_sigs, SIGTSTP);
        sigaddset(&default_sigs, SIGTTIN);
        sigaddset(&default_sigs, SIGTTOU);
        posix_spawnattr_setsigdefault(&attr, &default_sigs);
        posix_spawnattr_setsigmask(&attr, &prev_mask);
        posix_spawnattr_setpgroup(&attr, 0);
        posix_spawnattr_setflags(&attr, spawn_flags);

        pid_t pid;
        int rc = posix_spawnp(&pid, sc->args[0], &actions, &attr, sc->args, environ);
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attr);

        if (rc != 0) {
            errno = rc;
            perror(sc->args[0]);
            sigprocmask(SIG_SETMASK, &prev_mask, NULL);
            return;
        }

        setpgid(pid, pid);
        if (is_interactive && !pl->background) {
            tcsetpgrp(STDIN_FILENO, pid);
        }

        int job_idx = add_job(pid, raw_line, JOB_RUNNING, 1);
        if (pl->background) {
            if (is_interactive && job_idx >= 0) {
                printf("[%d] %d\n", jobs[job_idx].id, pid);
            }
            sigprocmask(SIG_SETMASK, &prev_mask, NULL);
        } else if (job_idx >= 0) {
            wait_for_foreground(job_idx, &prev_mask);
        } else {
            sigprocmask(SIG_SETMASK, &prev_mask, NULL);
        }
        return;
    }
#endif

    int num_pipes = pl->num_cmds - 1;
    int pipefds[2 * MAX_CMDS];

    for (int i = 0; i < num_pipes; i++) {
        if (pipe(pipefds + i * 2) < 0) {
            perror("pipe");
            sigprocmask(SIG_SETMASK, &prev_mask, NULL);
            return;
        }
    }

    pid_t pgid = 0;

    for (int i = 0; i < pl->num_cmds; i++) {
        SubCommand *sc = &pl->cmds[i];
        pid_t pid = fork();

        if (pid < 0) {
            perror("fork");
            break;
        } else if (pid == 0) {
            if (pgid == 0) pgid = getpid();
            setpgid(0, pgid);

            if (is_interactive) {
                if (!pl->background) {
                    tcsetpgrp(STDIN_FILENO, pgid);
                }
                signal(SIGINT, SIG_DFL);
                signal(SIGQUIT, SIG_DFL);
                signal(SIGTSTP, SIG_DFL);
                signal(SIGTTIN, SIG_DFL);
                signal(SIGTTOU, SIG_DFL);
                signal(SIGCHLD, SIG_DFL);
            }
            sigprocmask(SIG_SETMASK, &prev_mask, NULL);

            if (i > 0) {
                dup2(pipefds[(i - 1) * 2], STDIN_FILENO);
            }
            if (i < num_pipes) {
                dup2(pipefds[i * 2 + 1], STDOUT_FILENO);
            }

            for (int j = 0; j < 2 * num_pipes; j++) {
                close(pipefds[j]);
            }

            if (sc->in_file) {
                int in_fd = open(sc->in_file, O_RDONLY);
                if (in_fd < 0) {
                    perror(sc->in_file);
                    exit(1);
                }
                dup2(in_fd, STDIN_FILENO);
                close(in_fd);
            }

            if (sc->out_file) {
                int flags = O_WRONLY | O_CREAT | (sc->append_out ? O_APPEND : O_TRUNC);
                int out_fd = open(sc->out_file, flags, 0644);
                if (out_fd < 0) {
                    perror(sc->out_file);
                    exit(1);
                }
                dup2(out_fd, STDOUT_FILENO);
                close(out_fd);
            }

            execvp(sc->args[0], sc->args);
            perror(sc->args[0]);
            exit(127);
        } else {
            if (pgid == 0) pgid = pid;
            setpgid(pid, pgid);
        }
    }

    for (int j = 0; j < 2 * num_pipes; j++) {
        close(pipefds[j]);
    }

    if (is_interactive && !pl->background && pgid > 0) {
        tcsetpgrp(STDIN_FILENO, pgid);
    }

    int job_idx = add_job(pgid, raw_line, JOB_RUNNING, pl->num_cmds);

    if (pl->background) {
        if (is_interactive && job_idx >= 0) {
            printf("[%d] %d\n", jobs[job_idx].id, pgid);
        }
        sigprocmask(SIG_SETMASK, &prev_mask, NULL);
    } else if (job_idx >= 0) {
        wait_for_foreground(job_idx, &prev_mask);
    } else {
        sigprocmask(SIG_SETMASK, &prev_mask, NULL);
    }
}

void process_line(char *line) {
    line[strcspn(line, "\r\n")] = '\0';
    char raw_copy[MAX_LINE];
    strncpy(raw_copy, line, MAX_LINE - 1);
    raw_copy[MAX_LINE - 1] = '\0';

    Pipeline pl;
    if (parse_pipeline(line, &pl)) {
        execute_pipeline(&pl, raw_copy);
        free_pipeline(&pl);
    }
}

int main(int argc, char **argv) {
    // Modo comando único: ./myshell -c "cmd1 | cmd2"
    if (argc >= 3 && strcmp(argv[1], "-c") == 0) {
        init_shell(0);
        char cmd_buf[MAX_LINE];
        strncpy(cmd_buf, argv[2], MAX_LINE - 1);
        cmd_buf[MAX_LINE - 1] = '\0';
        process_line(cmd_buf);
        return 0;
    }

    // Modo execução de script: ./myshell script.sh
    if (argc >= 2) {
        init_shell(0);
        FILE *input = fopen(argv[1], "r");
        if (!input) {
            perror(argv[1]);
            return 1;
        }
        char linha[MAX_LINE];
        while (fgets(linha, MAX_LINE, input) != NULL) {
            process_line(linha);
        }
        fclose(input);
        return 0;
    }

    // Modo interativo
    init_shell(1);
    if (is_interactive) {
        rl_catch_signals = 0;
        while (1) {
            if (bg_status_changed) {
                notify_and_clean_done_jobs();
            }

            if (sigsetjmp(prompt_jmp, 1) != 0) {
                printf("\n");
                if (bg_status_changed) {
                    notify_and_clean_done_jobs();
                }
            }

            can_jump = 1;
            char *input_line = readline("myshell> ");
            can_jump = 0;

            if (input_line == NULL) {
                printf("\n");
                break;
            }

            if (strlen(input_line) > 0) {
                add_history(input_line);
                char linha[MAX_LINE];
                strncpy(linha, input_line, MAX_LINE - 1);
                linha[MAX_LINE - 1] = '\0';
                process_line(linha);
            }
            free(input_line);
        }
        return 0;
    }

    char linha[MAX_LINE];
    while (fgets(linha, MAX_LINE, stdin) != NULL) {
        process_line(linha);
    }
    return 0;
}
