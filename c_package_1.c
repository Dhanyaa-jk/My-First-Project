/*
 * MINI TERMINAL AND COMMAND SIMULATOR IN C
 * J. K. Dhanyaa (26PW07) | G. Prerana (26PW09) - M.Sc. Software Systems
 *
 * Flow: prompt -> read input -> split into command + arguments -> validate
 *       -> call the matching function -> show result -> repeat until "exit".
 * Concept tags: [MACRO] [ENUM] [STRUCT] [UNION] [ARRAY] [STRING] [POINTER]
 *   [FUNC-PTR] [DYNAMIC] [RECURSION] [STORAGE] [CAST] [CMDLINE] [FILE] [SWITCH] [LOOP]
 * Compile: gcc mini_terminal.c -o mini_terminal
 * Run    : ./mini_terminal   (interactive)  or  ./mini_terminal ls -l   (one command)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>

/* [MACRO] conditional compilation: Windows or Linux/macOS */
#ifdef _WIN32
  #include <direct.h>
  #define MAKE_DIR(p)   mkdir(p)
  #define CLEAR_COMMAND "cls"
#else
  #include <unistd.h>
  #define MAKE_DIR(p)   mkdir((p), 0755)
  #define CLEAR_COMMAND "clear"
#endif

/* [MACRO] constants and a function-like macro */
#define VERSION       "1.0"
#define MAX_LINE      512             /* longest command line            */
#define MAX_ARGS      32              /* maximum tokens in one command   */
#define MAX_HISTORY   50              /* commands remembered by history  */
#define MAX_PATH_LEN  1024
#define MAX_DEPTH     8               /* recursion limit for tree / find */
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define JOIN_PATH(out, dir, name) snprintf((out), sizeof(out), "%s/%s", (dir), (name))   /* out must be an array */

/* [ENUM] result codes returned by every command */
enum { STATUS_OK = 0, STATUS_ERROR = 1, STATUS_EXIT = -1 };
typedef enum { UNIT_BYTES, UNIT_KB, UNIT_MB } SizeUnit;

/* [UNION] a size is held either as raw bytes or as a scaled value; the
 * member in use is decided by SizeUnit (only one is valid at a time).   */
typedef union { long bytes; double scaled; } SizeValue;

typedef struct {                                   /* [STRUCT] file details */
    char      name[MAX_PATH_LEN];
    int       isDirectory;
    SizeUnit  unit;
    SizeValue size;
    time_t    modified;
} FileInfo;

typedef int (*Handler)(int n, char **a);           /* [FUNC-PTR] command function type */

typedef struct {                                   /* one row of the command table */
    const char *name;
    int         minArgs, maxArgs;                  /* maxArgs -1 = any number */
    const char *usage, *description;
    Handler     run;                               /* function that executes it */
} CommandInfo;

typedef struct { char **argv; int argc; char *buffer; } ParsedCommand;

int g_totalCommands = 0;                           /* [STORAGE] global: lives for the whole run */
static char history[MAX_HISTORY][MAX_LINE];        /* [ARRAY] 2-D array of command strings */
static int  historyCount = 0;

/* ========================= [STRING] [POINTER] UTILITIES =================== */

static void *xmalloc(size_t n) {                   /* [DYNAMIC] malloc that exits cleanly on failure */
    void *p = malloc(n);
    if (p == NULL) { fprintf(stderr, "Out of memory\n"); exit(EXIT_FAILURE); }
    return p;
}
static char *my_strdup(const char *s) {            /* copy a string onto the heap */
    size_t len = strlen(s) + 1;
    return memcpy(xmalloc(len), s, len);
}
static size_t my_strlen(const char *s) {           /* [POINTER] length by pointer arithmetic */
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}
static char *trim(char *s) {                       /* [POINTER] strip white space in place */
    char *end;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '\0') return s;
    end = s + my_strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end)) end--;
    end[1] = '\0';
    return s;
}
static const char *my_stristr(const char *h, const char *n) {   /* case-insensitive strstr */
    size_t len = strlen(n), i;
    for (; *h || !len; h++) {
        for (i = 0; i < len && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)n[i]); i++)
            ;
        if (i == len) return h;
    }
    return NULL;
}
static char *join_args(int n, char **a, int from) {   /* [DYNAMIC] join a[from..n-1] with spaces */
    size_t total = 1;
    char *s;
    int i;
    for (i = from; i < n; i++) total += strlen(a[i]) + 1;
    s = xmalloc(total);
    s[0] = '\0';
    for (i = from; i < n; i++) {
        strcat(s, a[i]);
        if (i < n - 1) strcat(s, " ");
    }
    return s;
}
static int fail(const char *cmd, const char *what) {      /* print "cmd: what: reason" */
    printf("%s: %s: %s\n", cmd, what, strerror(errno));
    return STATUS_ERROR;
}
static int usage_error(const char *usage) {
    printf("Usage: %s\n", usage);
    return STATUS_ERROR;
}

/* ============================ FILE INFORMATION ============================ */

static int get_file_info(const char *path, FileInfo *out) {   /* fills a FileInfo; 0 = success */
    struct stat st;
    double size;
    if (stat(path, &st) != 0) return -1;
    snprintf(out->name, sizeof(out->name), "%s", path);
    out->isDirectory = S_ISDIR(st.st_mode) ? 1 : 0;
    out->modified = st.st_mtime;
    size = (double)st.st_size;                                 /* [CAST] integer -> double */
    if (size < 1024.0) {
        out->unit = UNIT_BYTES;
        out->size.bytes = (long)st.st_size;
    } else {
        out->unit = (size < 1048576.0) ? UNIT_KB : UNIT_MB;
        out->size.scaled = size / (out->unit == UNIT_KB ? 1024.0 : 1048576.0);
    }
    return 0;
}
static void format_size(const FileInfo *fi, char *buf, size_t size) {
    switch (fi->unit) {                                        /* [SWITCH] */
        case UNIT_BYTES: snprintf(buf, size, "%ld B", fi->size.bytes);    break;
        case UNIT_KB:    snprintf(buf, size, "%.2f KB", fi->size.scaled); break;
        case UNIT_MB:    snprintf(buf, size, "%.2f MB", fi->size.scaled); break;
    }
}
static int is_directory(const char *path) {
    FileInfo fi;
    return get_file_info(path, &fi) == 0 && fi.isDirectory;
}
static int cmp_names(const void *x, const void *y) {
    return strcmp(*(char *const *)x, *(char *const *)y);
}

/* [DYNAMIC][POINTER] read a directory into a sorted, growable array of names */
static char **read_dir_sorted(const char *path, size_t *count) {
    DIR *d = opendir(path);
    struct dirent *e;
    size_t cap = 16, n = 0;
    char **names, **tmp;

    *count = 0;
    if (d == NULL) return NULL;
    names = xmalloc(cap * sizeof(char *));
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (n == cap) {
            tmp = realloc(names, (cap *= 2) * sizeof(char *));     /* [DYNAMIC] grow the array */
            if (tmp == NULL) break;
            names = tmp;
        }
        names[n++] = my_strdup(e->d_name);
    }
    closedir(d);
    qsort(names, n, sizeof(char *), cmp_names);
    *count = n;
    return names;
}
static void free_names(char **names, size_t count) {
    size_t i;
    for (i = 0; i < count; i++) free(names[i]);
    free(names);
}

/* ===================== COMMANDS (all share one signature) ================= */

static int cmd_help(int n, char **a);              /* needs the table, so it is defined below it */

static int cmd_ls(int n, char **a) {               /* ls [-l] [path] */
    int longFormat = 0, i;
    const char *path = ".";
    size_t count, k;
    char **names;

    for (i = 0; i < n; i++) {
        if (strcmp(a[i], "-l") == 0) longFormat = 1;
        else path = a[i];
    }
    if ((names = read_dir_sorted(path, &count)) == NULL) return fail("ls", path);
    for (k = 0; k < count; k++) {
        char full[MAX_PATH_LEN], sz[32], when[32];
        FileInfo fi;
        JOIN_PATH(full, path, names[k]);
        if (get_file_info(full, &fi) != 0) { printf("%s\n", names[k]); continue; }
        if (longFormat) {
            format_size(&fi, sz, sizeof(sz));
            strftime(when, sizeof(when), "%Y-%m-%d %H:%M", localtime(&fi.modified));
            printf("%c %12s  %s  %s\n", fi.isDirectory ? 'd' : '-', sz, when, names[k]);
        } else {
            printf("%s%s\n", names[k], fi.isDirectory ? "/" : "");
        }
    }
    if (count == 0) printf("(empty)\n");
    free_names(names, count);
    return STATUS_OK;
}
static int cmd_pwd(int n, char **a) {
    char cwd[MAX_PATH_LEN];
    if (getcwd(cwd, sizeof(cwd)) == NULL) return fail("pwd", ".");
    printf("%s\n", cwd);
    return STATUS_OK;
}
static int cmd_cd(int n, char **a) {
    return chdir(a[0]) != 0 ? fail("cd", a[0]) : STATUS_OK;
}
static int cmd_mkdir(int n, char **a) {
    if (MAKE_DIR(a[0]) != 0) return fail("mkdir", a[0]);
    printf("Directory '%s' created.\n", a[0]);
    return STATUS_OK;
}
static int cmd_rmdir(int n, char **a) {
    if (rmdir(a[0]) != 0) return fail("rmdir", a[0]);
    printf("Directory '%s' removed.\n", a[0]);
    return STATUS_OK;
}
static int cmd_touch(int n, char **a) {            /* [FILE] create an empty file */
    FILE *fp = fopen(a[0], "a");
    if (fp == NULL) return fail("touch", a[0]);
    fclose(fp);
    printf("File '%s' ready.\n", a[0]);
    return STATUS_OK;
}
static int write_file(int n, char **a, const char *mode) {   /* [FILE] "w" = overwrite, "a" = append */
    char *text = join_args(n, a, 1);                          /* everything after the file name */
    FILE *fp = fopen(a[0], mode);
    int ok = (fp != NULL);
    if (ok) {
        fprintf(fp, "%s\n", text);
        fclose(fp);
        printf("%s %lu character(s) to '%s'.\n", mode[0] == 'w' ? "Wrote" : "Appended",
               (unsigned long)strlen(text), a[0]);
    } else fail(mode[0] == 'w' ? "write" : "append", a[0]);
    free(text);
    return ok ? STATUS_OK : STATUS_ERROR;
}
static int cmd_write(int n, char **a)  { return write_file(n, a, "w"); }
static int cmd_append(int n, char **a) { return write_file(n, a, "a"); }

static int cmd_cat(int n, char **a) {              /* [FILE] cat [-n] <file> */
    int numbered = (n == 2), lineNo = 1;
    char line[MAX_LINE], last = '\n';
    FILE *fp;

    if (numbered && strcmp(a[0], "-n") != 0) return usage_error("cat [-n] <file>");
    if ((fp = fopen(a[n - 1], "r")) == NULL) return fail("cat", a[n - 1]);
    while (fgets(line, sizeof(line), fp) != NULL) {            /* [LOOP] */
        if (numbered) printf("%4d  ", lineNo++);
        fputs(line, stdout);
        last = line[strlen(line) - 1];
    }
    if (last != '\n') putchar('\n');                           /* keep the prompt on a new line */
    fclose(fp);
    return STATUS_OK;
}
static int cmd_rm(int n, char **a) {
    if (is_directory(a[0])) { printf("rm: '%s' is a directory (use rmdir)\n", a[0]); return STATUS_ERROR; }
    if (remove(a[0]) != 0) return fail("rm", a[0]);
    printf("File '%s' deleted.\n", a[0]);
    return STATUS_OK;
}
static void find_walk(const char *dir, const char *pattern, int depth, int *found) {
    size_t count, i;                               /* [RECURSION] calls itself for every sub-directory */
    char **names;

    if (depth > MAX_DEPTH || (names = read_dir_sorted(dir, &count)) == NULL) return;
    for (i = 0; i < count; i++) {
        char full[MAX_PATH_LEN];
        JOIN_PATH(full, dir, names[i]);
        if (my_stristr(names[i], pattern) != NULL) { printf("%s\n", full); (*found)++; }
        if (is_directory(full)) find_walk(full, pattern, depth + 1, found);   /* recursive call */
    }
    free_names(names, count);
}
static int cmd_find(int n, char **a) {
    const char *start = (n == 2) ? a[1] : ".";
    int found = 0;
    if (!is_directory(start)) { printf("find: '%s' is not a directory\n", start); return STATUS_ERROR; }
    find_walk(start, a[0], 0, &found);
    printf("%d match(es) found.\n", found);
    return STATUS_OK;
}
static int cmd_grep(int n, char **a) {             /* [FILE][STRING] grep [-i] <text> <file> */
    int ignoreCase = (n == 3), lineNo = 0, matches = 0;
    const char *text = a[n - 2], *file = a[n - 1];
    char line[MAX_LINE];
    FILE *fp;

    if (ignoreCase && strcmp(a[0], "-i") != 0) return usage_error("grep [-i] <text> <file>");
    if ((fp = fopen(file, "r")) == NULL) return fail("grep", file);
    while (fgets(line, sizeof(line), fp) != NULL) {
        lineNo++;
        if ((ignoreCase ? my_stristr(line, text) : strstr(line, text)) != NULL) {
            matches++;
            line[strcspn(line, "\r\n")] = '\0';
            printf("%4d: %s\n", lineNo, line);
        }
    }
    fclose(fp);
    printf("%d matching line(s).\n", matches);
    return STATUS_OK;
}
static int cmd_info(int n, char **a) {
    FileInfo fi;
    char sz[32], when[64];
    if (get_file_info(a[0], &fi) != 0) return fail("info", a[0]);
    format_size(&fi, sz, sizeof(sz));
    strftime(when, sizeof(when), "%A, %d %B %Y %H:%M:%S", localtime(&fi.modified));
    printf("Name     : %s\nType     : %s\nSize     : %s\nModified : %s\n",
           fi.name, fi.isDirectory ? "Directory" : "Regular file", sz, when);
    return STATUS_OK;
}

/* [RECURSION][LOOP] draw a directory tree; the indentation loop is a nested loop */
static void tree_walk(const char *dir, int depth, int *files, int *dirs) {
    size_t count, i;
    char **names;

    if (depth >= MAX_DEPTH || (names = read_dir_sorted(dir, &count)) == NULL) return;
    for (i = 0; i < count; i++) {
        char full[MAX_PATH_LEN];
        int d, isDir;
        if (names[i][0] == '.') continue;                      /* skip hidden entries */
        JOIN_PATH(full, dir, names[i]);
        isDir = is_directory(full);
        for (d = 0; d < depth; d++) printf("|   ");             /* nested loop: indentation */
        printf("|-- %s%s\n", names[i], isDir ? "/" : "");
        if (isDir) { (*dirs)++; tree_walk(full, depth + 1, files, dirs); }   /* recursive call */
        else (*files)++;
    }
    free_names(names, count);
}
static int cmd_tree(int n, char **a) {
    const char *start = (n == 1) ? a[0] : ".";
    int files = 0, dirs = 0;
    if (!is_directory(start)) { printf("tree: '%s' is not a directory\n", start); return STATUS_ERROR; }
    printf("%s\n", start);
    tree_walk(start, 0, &files, &dirs);
    printf("\n%d directorie(s), %d file(s)\n", dirs, files);
    return STATUS_OK;
}
static int cmd_history(int n, char **a) {
    int i;
    if (historyCount == 0) printf("(no history yet)\n");
    for (i = 0; i < historyCount; i++) printf("%4d  %s\n", i + 1, history[i]);
    return STATUS_OK;
}
static int cmd_clear(int n, char **a) {
    if (system(CLEAR_COMMAND) != 0) printf("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n");   /* fallback */
    return STATUS_OK;
}
static int cmd_exit(int n, char **a) { return STATUS_EXIT; }

/* ===================== [ARRAY][FUNC-PTR] COMMAND TABLE ==================== */
static const CommandInfo commandTable[] = {
    { "help",    0,  1, "help [command]",            "Show all commands or help for one",      cmd_help },
    { "ls",      0,  2, "ls [-l] [path]",            "List files and directories",             cmd_ls },
    { "pwd",     0,  0, "pwd",                       "Print the current directory",            cmd_pwd },
    { "cd",      1,  1, "cd <directory>",            "Change the current directory",           cmd_cd },
    { "mkdir",   1,  1, "mkdir <directory>",         "Create a directory",                     cmd_mkdir },
    { "rmdir",   1,  1, "rmdir <directory>",         "Remove an empty directory",              cmd_rmdir },
    { "touch",   1,  1, "touch <file>",              "Create an empty file",                   cmd_touch },
    { "write",   2, -1, "write <file> <text...>",    "Write text to a file (overwrites)",      cmd_write },
    { "append",  2, -1, "append <file> <text...>",   "Append text to a file",                  cmd_append },
    { "cat",     1,  2, "cat [-n] <file>",           "Display a file (-n numbers the lines)",  cmd_cat },
    { "rm",      1,  1, "rm <file>",                 "Delete a file",                          cmd_rm },
    { "find",    1,  2, "find <name> [directory]",   "Search for files by name (recursive)",   cmd_find },
    { "grep",    2,  3, "grep [-i] <text> <file>",   "Search for text inside a file",          cmd_grep },
    { "info",    1,  1, "info <path>",               "Show file information",                  cmd_info },
    { "tree",    0,  1, "tree [directory]",          "Show directory structure (recursive)",   cmd_tree },
    { "history", 0,  0, "history",                   "Show previously entered commands",       cmd_history },
    { "clear",   0,  0, "clear",                     "Clear the screen",                       cmd_clear },
    { "exit",    0,  0, "exit",                      "Quit the simulator",                     cmd_exit }
};

static const CommandInfo *lookup_command(const char *name) {
    size_t i;
    for (i = 0; i < ARRAY_SIZE(commandTable); i++)
        if (strcmp(commandTable[i].name, name) == 0) return &commandTable[i];
    return NULL;
}
static int cmd_help(int n, char **a) {
    const CommandInfo *ci;
    size_t i;
    if (n == 1) {
        if ((ci = lookup_command(a[0])) == NULL) { printf("help: no such command '%s'\n", a[0]); return STATUS_ERROR; }
        printf("Usage      : %s\nDescription: %s\n", ci->usage, ci->description);
        return STATUS_OK;
    }
    printf("\nAvailable commands:\n");
    for (i = 0; i < ARRAY_SIZE(commandTable); i++)
        printf("  %-8s %-26s %s\n", commandTable[i].name, commandTable[i].usage, commandTable[i].description);
    printf("\nTip: put text with spaces inside \"double quotes\".\n");
    return STATUS_OK;
}

/* ===================== INPUT PARSING AND EXECUTION ======================== */

/* [STRING][DYNAMIC] split a line into tokens; "quoted text" stays one token */
static ParsedCommand *parse_input(const char *line) {
    ParsedCommand *pc = xmalloc(sizeof(ParsedCommand));
    char *p = pc->buffer = my_strdup(line);
    pc->argv = xmalloc(sizeof(char *) * MAX_ARGS);
    pc->argc = 0;
    while (*p && pc->argc < MAX_ARGS - 1) {                    /* [LOOP] */
        while (isspace((unsigned char)*p)) p++;
        if (*p == '\0') break;
        if (*p == '"') {                                       /* quoted token */
            pc->argv[pc->argc++] = ++p;
            while (*p && *p != '"') p++;
        } else {                                               /* plain token */
            pc->argv[pc->argc++] = p;
            while (*p && !isspace((unsigned char)*p)) p++;
        }
        if (*p) *p++ = '\0';
    }
    pc->argv[pc->argc] = NULL;
    return pc;
}
static void free_parsed(ParsedCommand *pc) {                   /* [DYNAMIC] release memory */
    free(pc->argv);
    free(pc->buffer);
    free(pc);
}
static void add_history(const char *line) {                    /* oldest entry dropped when full */
    if (historyCount == MAX_HISTORY) {
        memmove(history[0], history[1], sizeof(history[0]) * (MAX_HISTORY - 1));
        historyCount--;
    }
    snprintf(history[historyCount++], MAX_LINE, "%s", line);
}

/* Validate the command, then call its function through the table. */
static int execute(ParsedCommand *pc) {
    static int errorCount = 0;                     /* [STORAGE] static local: keeps its value between calls */
    extern int g_totalCommands;                    /* [STORAGE] extern declaration of the global above      */
    const CommandInfo *ci;
    int n, status;

    if (pc->argc == 0) return STATUS_OK;
    g_totalCommands++;
    if ((ci = lookup_command(pc->argv[0])) == NULL) {
        printf("%s: command not found. Type 'help' for a list of commands.\n", pc->argv[0]);
        errorCount++;
        return STATUS_ERROR;
    }
    n = pc->argc - 1;                              /* number of arguments (command name excluded) */
    if (n < ci->minArgs || (ci->maxArgs >= 0 && n > ci->maxArgs)) {
        errorCount++;
        return usage_error(ci->usage);
    }
    status = ci->run(n, pc->argv + 1);             /* [FUNC-PTR][POINTER] call the handler with the first argument */
    switch (status) {                              /* [SWITCH] */
        case STATUS_ERROR: errorCount++; break;
        case STATUS_EXIT:  printf("Goodbye! %d command(s) executed, %d error(s).\n", g_totalCommands, errorCount); break;
        default: break;
    }
    return status;
}

/* ================================== MAIN ================================== */

int main(int argc, char *argv[]) {                 /* [CMDLINE] argc / argv */
    char line[MAX_LINE], cwd[MAX_PATH_LEN], *input;
    register int status = STATUS_OK;               /* [STORAGE] register hint */
    ParsedCommand *pc;

    if (argc > 1) {                                /* single-command mode: ./mini_terminal ls -l */
        char *joined = join_args(argc, argv, 1);
        pc = parse_input(joined);
        status = execute(pc);
        free_parsed(pc);
        free(joined);
        return status == STATUS_ERROR ? EXIT_FAILURE : EXIT_SUCCESS;
    }

    printf("MiniTerm v%s - Mini Terminal and Command Simulator in C\n", VERSION);
    printf("Type 'help' to see the commands, 'exit' to quit.\n");

    while (status != STATUS_EXIT) {                /* main loop: prompt -> read -> execute */
        if (getcwd(cwd, sizeof(cwd)) == NULL) strcpy(cwd, "?");
        printf("\n%s> ", cwd);
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) == NULL) break;   /* EOF (Ctrl+D) */
        if (strchr(line, '\n') == NULL) {                      /* line too long: discard the rest */
            int c;
            while ((c = getchar()) != '\n' && c != EOF) ;
            printf("Input too long (max %d characters).\n", MAX_LINE - 1);
            continue;
        }
        input = trim(line);
        if (*input == '\0') continue;
        add_history(input);
        pc = parse_input(input);
        status = execute(pc);
        free_parsed(pc);
    }
    return EXIT_SUCCESS;
}

