#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "Reality.h"
#include "Addiction.h"
#include "Reward.h"
#include "r2_diary.h"
#include "Log.h"
#include "Visual.h"
#include "r2.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <math.h>
#include <limits.h>
#include <inttypes.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define REALITY_MAX_TEXT 4096

static sqlite3 *reality_db = NULL;
static sqlite3 *fridge_db = NULL;
static pthread_mutex_t reality_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t fridge_lock = PTHREAD_MUTEX_INITIALIZER;
/* Serializes a purchase from durable intent through inventory commit, including all other money mutations. */
static pthread_mutex_t purchase_lock = PTHREAD_MUTEX_INITIALIZER;
/* Serialize staged location delivery across the two persistent databases. */
static pthread_mutex_t location_transition_lock = PTHREAD_MUTEX_INITIALIZER;
/* Serializes independent destination publication and Reality acknowledgements.
 * Mirror reservations and all file writers are protected by reality_lock. */
static pthread_mutex_t factual_replay_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t food_learning_replay_lock = PTHREAD_MUTEX_INITIALIZER;
static sqlite3_int64 food_learning_cursor[2];
static void food_learning_replay(void);
static int64_t factual_log_cursor = 0;

static int reality_ready = 0;
static int reality_eat_internal(const char *food, double fullness, int consume_tracked_item, double energy_override,
                                const char *fridge_ingredients, const char *fridge_taste,
                                int64_t *experience_out);
static int purchase_journal_recover(void);
static int inventory_prepare_mutation(void);
/* Clock/needs changes share the inventory transaction owner's lock. */
static int reality_tick_purchase_locked(void);
static int location_delivery_replay(void);
static int record_starvation_owned(void);
static int reality_add_item_internal(const char *name, const char *description,
                                     const char *container, int quantity, int from_fridge);
static int reality_remove_item_internal(const char *name, int to_fridge);

/* The hunger field is a 0..100 fullness meter: it drains to zero over three
 * modeled hours without food and rises when R2 eats. The separate 72-hour
 * starvation marker tracks elapsed time since a qualifying meal. Sleepiness
 * rises by 12.5/hour and energy falls by 10/hour; sleep recovery reverses those rates. */
static const double HUNGER_PER_SECOND = 100.0 / (3.0 * 3600.0);
static const double SATIETY_PER_SECOND = 0.1 / 4.75;
static const double SLEEPINESS_PER_SECOND = 12.5 / 3600.0;
static const double ENERGY_DRAIN_PER_SECOND = 10.0 / 3600.0;

static int exec_sql(const char *sql)
{
    char *error = NULL;
    int rc = sqlite3_exec(reality_db, sql, NULL, NULL, &error);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Reality] SQLite: %s\n", error ? error : "unknown error");
        sqlite3_free(error);
        return -1;
    }
    return 0;
}

static int mkdir_one(const char *path)
{
    if (mkdir(path, 0755) == 0 || errno == EEXIST) {
        struct stat st;
        return (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
    }
    return -1;
}

static int ensure_dir_tree(const char *path)
{
    if (!path || !*path) return -1;
    char copy[4096]; size_t n = strlen(path);
    if (n >= sizeof(copy)) return -1;
    memcpy(copy, path, n + 1);
    while (n > 1 && copy[n - 1] == '/') copy[--n] = '\0';
    for (char *p = copy + (copy[0] == '/' ? 1 : 0); ; ++p) {
        if (*p != '/' && *p != '\0') continue;
        char saved = *p; *p = '\0';
        if (*copy && mkdir_one(copy) != 0) return -1;
        *p = saved; if (!saved) break;
    }
    return 0;
}
/* Physical money files are authoritative. Each money/money(N) file is $1;
 * change.txt stores cents below $1. SQLite/account.txt are derived summaries.
 * Reads never create missing money files, so deleted/spent cash stays gone. */
static int money_name_is_bill(const char *name)
{
    if (!name) return 0;
    if (!strcmp(name, "money")) return 1;
    size_t n = strlen(name);
    if (n < 8 || strncmp(name, "money(", 6) || name[n-1] != ')') return 0;
    for (size_t i=6; i+1<n; ++i)
        if (!isdigit((unsigned char)name[i])) return 0;
    return 1;
}
static void money_dir_path(int bank, char *out, size_t cap)
{
    if (bank) snprintf(out, cap, "%s/room/piggybank", R2_ROOT);
    else snprintf(out, cap, "%s/Pockets/Wallet", R2_ROOT);
}
static int money_bill_count(const char *dir)
{
    DIR *dp=opendir(dir);
    if (!dp) return -1;
    int count=0; struct dirent *entry;
    while ((entry=readdir(dp)) != NULL) {
        if (!money_name_is_bill(entry->d_name)) continue;
        char path[2048]; struct stat st;
        int n=snprintf(path,sizeof(path),"%s/%s",dir,entry->d_name);
        if (n>0 && (size_t)n<sizeof(path) && lstat(path,&st)==0 && S_ISREG(st.st_mode)) ++count;
    }
    closedir(dp);
    return count;
}
static int money_change_cents(const char *dir)
{
    char path[2048];
    int n = snprintf(path, sizeof(path), "%s/change.txt", dir);
    if (n <= 0 || (size_t)n >= sizeof(path))
        return -1;

    /* Open the authoritative file without following a symlink, then validate
       the opened inode. lstat()+fopen() leaves a race between those operations. */
    /* Nonblocking open lets fstat reject a FIFO without waiting for a writer. */
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return errno == ENOENT ? 0 : -1;

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }

    char buffer[64];
    size_t used = 0;
    for (;;) {
        if (used == sizeof(buffer) - 1) {
            char extra;
            ssize_t extra_read;
            do {
                extra_read = read(fd, &extra, 1);
            } while (extra_read < 0 && errno == EINTR);
            if (extra_read != 0) {
                close(fd);
                return -1;
            }
            break;
        }

        ssize_t got = read(fd, buffer + used, sizeof(buffer) - 1 - used);
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0) {
            close(fd);
            return -1;
        }
        if (got == 0)
            break;
        used += (size_t)got;
    }
    if (close(fd) != 0)
        return -1;
    if (memchr(buffer, '\0', used) != NULL)
        return -1; /* Embedded NUL must not hide trailing file contents. */
    buffer[used] = '\0';

    if (strncmp(buffer, "cents=", 6) != 0)
        return -1;
    errno = 0;
    char *end = NULL;
    long cents = strtol(buffer + 6, &end, 10);
    if (errno != 0 || end == buffer + 6)
        return -1;
    while (end && (*end == ' ' || *end == '\t' ||
                   *end == '\r' || *end == '\n'))
        ++end;
    return end && *end == '\0' && cents >= 0 && cents < 100
        ? (int)cents : -1;
}
static int money_create_bill(const char *dir)
{
    char path[2048], name[64];
    for (unsigned long suffix=0; suffix<1000000UL; ++suffix) {
        if (!suffix) snprintf(name,sizeof(name),"money");
        else snprintf(name,sizeof(name),"money(%lu)",suffix);
        int n=snprintf(path,sizeof(path),"%s/%s",dir,name);
        if (n<=0 || (size_t)n>=sizeof(path)) return -1;
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0644);
        if (fd>=0) {
            static const char note[]="denomination=1.00\n";
            size_t offset = 0;
            int failed = 0;
            while (offset < sizeof(note) - 1) {
                ssize_t wrote = write(fd, note + offset, sizeof(note) - 1 - offset);
                if (wrote < 0 && errno == EINTR) continue;
                if (wrote <= 0) { failed = 1; break; }
                offset += (size_t)wrote;
            }
            if (!failed && fsync(fd) != 0) failed = 1;
            if (close(fd) != 0) failed = 1;
            if (failed) { (void)unlink(path); return -1; }
            return 0;
        }
        if (errno!=EEXIST) return -1;
    }
    return -1;
}

static int money_sync_directory(const char *path)
{
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -1;
    int rc = fsync(fd);
    if (close(fd) != 0) rc = -1;
    return rc == 0 ? 0 : -1;
}

static int money_write_all(int fd, const char *data, size_t length)
{
    size_t offset = 0;
    while (offset < length) {
        ssize_t n = write(fd, data + offset, length - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        offset += (size_t)n;
    }
    return 0;
}

static int money_txn_path(char *out, size_t cap, const char *txn, const char *leaf)
{
    int n = snprintf(out, cap, "%s/%s", txn, leaf);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

static int money_write_phase(const char *txn, const char *state)
{
    char phase[4096], temp[4096];
    if (money_txn_path(phase, sizeof(phase), txn, "phase") != 0 ||
        money_txn_path(temp, sizeof(temp), txn, ".phase.tmp") != 0) return -1;
    /* A crash before the atomic rename can leave an unpublished marker. */
    if (unlink(temp) != 0 && errno != ENOENT) return -1;
    int fd = open(temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    size_t length = strlen(state);
    int rc = money_write_all(fd, state, length);
    if (rc == 0 && fsync(fd) != 0) rc = -1;
    if (close(fd) != 0) rc = -1;
    if (rc == 0 && rename(temp, phase) != 0) rc = -1;
    if (rc != 0) {
        (void)unlink(temp);
        return -1; /* Marker was not published. */
    }
#ifdef R2_MONEY_TEST_FAILURE_INJECTION
    if (!strcmp(state, "committed\n") &&
        getenv("R2_TEST_MONEY_FAIL_AFTER_COMMIT_RENAME")) {
        (void)unsetenv("R2_TEST_MONEY_FAIL_AFTER_COMMIT_RENAME");
        return 1; /* Published, but directory sync has not succeeded. */
    }
#endif
    return money_sync_directory(txn) == 0 ? 0 : 1;
}

static int money_remove_auth_files(const char *dir)
{
    DIR *dp = opendir(dir);
    if (!dp) return -1;
    struct dirent *entry;
    int rc = 0;
    while ((entry = readdir(dp)) != NULL) {
        if (!money_name_is_bill(entry->d_name) && strcmp(entry->d_name, "change.txt")) continue;
        char path[8192];
        int n = snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        struct stat st;
        if (n <= 0 || (size_t)n >= sizeof(path) ||
            lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || unlink(path) != 0) {
            rc = -1;
            break;
        }
    }
    if (closedir(dp) != 0) rc = -1;
    return rc;
}

static int money_restore_backup(const char *dir, const char *backup)
{
    DIR *dp = opendir(backup);
    if (!dp) return -1;
    struct dirent *entry;
    int rc = 0;
    while ((entry = readdir(dp)) != NULL) {
        if (!money_name_is_bill(entry->d_name) && strcmp(entry->d_name, "change.txt")) continue;
        char from[8192], to[8192];
        struct stat original, existing;
        int a = snprintf(from, sizeof(from), "%s/%s", backup, entry->d_name);
        int b = snprintf(to, sizeof(to), "%s/%s", dir, entry->d_name);
        if (a <= 0 || (size_t)a >= sizeof(from) || b <= 0 || (size_t)b >= sizeof(to) ||
            lstat(from, &original) != 0 || !S_ISREG(original.st_mode)) {
            rc = -1;
            break;
        }
        /* Keep the original link in backup until the restored directory and
           rollback marker are durable. A retry can recognize its own links. */
        if (link(from, to) != 0 &&
            (errno != EEXIST || lstat(to, &existing) != 0 ||
             existing.st_dev != original.st_dev || existing.st_ino != original.st_ino)) {
            rc = -1;
            break;
        }
    }
    if (closedir(dp) != 0) rc = -1;
    if (rc == 0 && money_sync_directory(backup) != 0) rc = -1;
    if (rc == 0 && money_sync_directory(dir) != 0) rc = -1;
    return rc;
}

static int money_clean_txn_dir(const char *txn)
{
    char stage[4096], backup[4096], phase[4096], temp[4096];
    if (money_txn_path(stage, sizeof(stage), txn, "new") != 0 ||
        money_txn_path(backup, sizeof(backup), txn, "backup") != 0 ||
        money_txn_path(phase, sizeof(phase), txn, "phase") != 0 ||
        money_txn_path(temp, sizeof(temp), txn, ".phase.tmp") != 0) return -1;
    const char *dirs[] = {stage, backup};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        DIR *dp = opendir(dirs[i]);
        if (!dp) {
            if (errno == ENOENT) continue;
            return -1;
        }
        struct dirent *entry;
        int rc = 0;
        while ((entry = readdir(dp)) != NULL) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            if (!money_name_is_bill(entry->d_name) && strcmp(entry->d_name, "change.txt")) {
                rc = -1;
                break;
            }
            char path[8192];
            struct stat st;
            int n = snprintf(path, sizeof(path), "%s/%s", dirs[i], entry->d_name);
            if (n <= 0 || (size_t)n >= sizeof(path) || lstat(path, &st) != 0 ||
                !S_ISREG(st.st_mode) || unlink(path) != 0) {
                rc = -1;
                break;
            }
        }
        if (closedir(dp) != 0) rc = -1;
        if (rc != 0) return -1;
        if (rmdir(dirs[i]) != 0 && errno != ENOENT) return -1;
    }
    if (unlink(phase) != 0 && errno != ENOENT) return -1;
    if (unlink(temp) != 0 && errno != ENOENT) return -1;
    if (money_sync_directory(txn) != 0) return -1;
    if (rmdir(txn) != 0 && errno != ENOENT) return -1;
    return 0;
}

static int money_recover_one_transaction(const char *dir, const char *txn)
{
    char stage[4096], backup[4096], phase[4096], state[32] = {0};
    if (money_txn_path(stage, sizeof(stage), txn, "new") != 0 ||
        money_txn_path(backup, sizeof(backup), txn, "backup") != 0 ||
        money_txn_path(phase, sizeof(phase), txn, "phase") != 0) return -1;

    int fd = open(phase, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0 && errno != ENOENT) return -1;
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
            close(fd);
            return -1;
        }
        size_t used = 0;
        while (used < sizeof(state) - 1) {
            ssize_t n = read(fd, state + used, sizeof(state) - 1 - used);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) { close(fd); return -1; }
            if (n == 0) break;
            used += (size_t)n;
        }
        int close_rc = close(fd);
        if (used == 0 || used == sizeof(state) - 1 || close_rc != 0 ||
            memchr(state, '\0', used)) return -1;
        /* Accept the historical bare state and one LF/CRLF terminator only.
           A valid-looking prefix must not authorize discarding backups. */
        if (state[used - 1] == '\n') {
            --used;
            if (used && state[used - 1] == '\r') --used;
        }
        state[used] = '\0';
    } else {
        /* No phase marker is safe only before any authoritative file moved. */
        DIR *dp = opendir(backup);
        if (!dp) return errno == ENOENT ? money_clean_txn_dir(txn) : -1;
        struct dirent *entry;
        int has_backup = 0;
        while ((entry = readdir(dp)) != NULL) {
            if (money_name_is_bill(entry->d_name) || !strcmp(entry->d_name, "change.txt")) {
                has_backup = 1;
                break;
            }
        }
        if (closedir(dp) != 0 || has_backup) return -1;
        return money_clean_txn_dir(txn);
    }

    if (!strcmp(state, "moving")) {
        /* Some old bills may still be in place; restore only names already backed up. */
        if (money_restore_backup(dir, backup) != 0) return -1;
    } else if (!strcmp(state, "installing")) {
        /* Make deletion durable before the first original file is restored.
           A later recovery can then resume restoration without deleting cash. */
        if (money_remove_auth_files(dir) != 0 || money_sync_directory(dir) != 0 ||
            money_write_phase(txn, "restoring\n") != 0 ||
            money_restore_backup(dir, backup) != 0) return -1;
    } else if (!strcmp(state, "restoring")) {
        if (money_restore_backup(dir, backup) != 0) return -1;
    } else if (strcmp(state, "committed") && strcmp(state, "rolled_back")) {
        /* Unknown/truncated state is not permission to discard the backup. */
        return -1;
    }
    if (money_sync_directory(dir) != 0) return -1;
    /* A marker observed after a failed rename-directory sync must become
       durable before cleanup discards the only original backup. */
    if ((!strcmp(state, "committed") || !strcmp(state, "rolled_back")) &&
        money_sync_directory(txn) != 0) return -1;
    if (strcmp(state, "committed") && strcmp(state, "rolled_back") &&
        money_write_phase(txn, "rolled_back\n") != 0) return -1;
    return money_clean_txn_dir(txn);
}

static int money_recover_transactions(const char *dir)
{
    DIR *root = opendir(dir);
    if (!root) return -1;
    struct dirent *entry;
    int result = 0;
    while ((entry = readdir(root)) != NULL) {
        if (strncmp(entry->d_name, ".r2-money-txn.", 14)) continue;
        char txn[4096];
        struct stat st;
        int n = snprintf(txn, sizeof(txn), "%s/%s", dir, entry->d_name);
        if (n <= 0 || (size_t)n >= sizeof(txn) ||
            lstat(txn, &st) != 0 || !S_ISDIR(st.st_mode) ||
            money_recover_one_transaction(dir, txn) != 0) {
            result = -1;
            break;
        }
    }
    if (closedir(root) != 0) result = -1;
    return result;
}

static int money_set_dir_balance(const char *dir, sqlite3_int64 cents, int *changed)
{
    if (changed) *changed = 0;
    if (cents < 0 || cents > 100000000LL || ensure_dir_tree(dir) != 0 ||
        money_recover_transactions(dir) != 0) return -1;

    DIR *dp = opendir(dir);
    if (!dp) return -1;
    struct dirent *entry;
    int rc = 0;
    while ((entry = readdir(dp)) != NULL) {
        if (!money_name_is_bill(entry->d_name) && strcmp(entry->d_name, "change.txt")) continue;
        char path[4096];
        struct stat st;
        int n = snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if (n <= 0 || (size_t)n >= sizeof(path) ||
            lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) { rc = -1; break; }
    }
    if (closedir(dp) != 0) rc = -1;
    if (rc) return -1;

    char templ[2200], txn[4096], stage[4096], backup[4096];
    int n = snprintf(templ, sizeof(templ), "%s/.r2-money-txn.XXXXXX", dir);
    if (n <= 0 || (size_t)n >= sizeof(templ)) return -1;
    char *made = mkdtemp(templ);
    if (!made) return -1;
    snprintf(txn, sizeof(txn), "%s", made);
    if (money_sync_directory(dir) != 0 ||
        money_txn_path(stage, sizeof(stage), txn, "new") != 0 ||
        money_txn_path(backup, sizeof(backup), txn, "backup") != 0 ||
        mkdir(stage, 0700) != 0 || mkdir(backup, 0700) != 0 ||
        money_sync_directory(txn) != 0) {
        (void)money_clean_txn_dir(txn);
        return -1;
    }

    for (sqlite3_int64 i = 0; i < cents / 100; ++i) {
        if (money_create_bill(stage) != 0) { rc = -1; break; }
#ifdef R2_MONEY_TEST_FAILURE_INJECTION
        if (i == 0 && getenv("R2_TEST_MONEY_STAGE_FAIL")) { rc = -1; break; }
#endif
    }
    int change = (int)(cents % 100);
    if (!rc && change) {
        char path[4096], value[32];
        n = snprintf(path, sizeof(path), "%s/change.txt", stage);
        if (n <= 0 || (size_t)n >= sizeof(path)) rc = -1;
        else {
            int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (fd < 0) rc = -1;
            else {
                int length = snprintf(value, sizeof(value), "cents=%d\n", change);
                if (money_write_all(fd, value, (size_t)length) != 0 || fsync(fd) != 0) rc = -1;
                if (close(fd) != 0) rc = -1;
                if (rc) (void)unlink(path);
            }
        }
    }
    if (rc == 0 && money_sync_directory(stage) != 0) rc = -1;
    if (rc != 0) {
        (void)money_clean_txn_dir(txn);
        return -1;
    }

    if (money_write_phase(txn, "moving\n") != 0) {
        (void)money_clean_txn_dir(txn);
        return -1;
    }
    dp = opendir(dir);
    if (!dp) { rc = -1; goto rollback; }
    while ((entry = readdir(dp)) != NULL) {
        if (!money_name_is_bill(entry->d_name) && strcmp(entry->d_name, "change.txt")) continue;
        char from[8192], to[8192];
        int a = snprintf(from, sizeof(from), "%s/%s", dir, entry->d_name);
        int b = snprintf(to, sizeof(to), "%s/%s", backup, entry->d_name);
        if (a <= 0 || (size_t)a >= sizeof(from) || b <= 0 ||
            (size_t)b >= sizeof(to) || rename(from, to) != 0) { rc = -1; break; }
#ifdef R2_MONEY_TEST_FAILURE_INJECTION
        if (getenv("R2_TEST_MONEY_FAIL_AFTER_BACKUP_MOVE")) { rc = -1; break; }
#endif
    }
    if (closedir(dp) != 0) rc = -1;
    if (rc != 0 || money_sync_directory(dir) != 0 || money_sync_directory(backup) != 0) {
        rc = -1;
        goto rollback;
    }

    if (money_write_phase(txn, "installing\n") != 0) { rc = -1; goto rollback; }
    dp = opendir(stage);
    if (!dp) { rc = -1; goto rollback; }
    while ((entry = readdir(dp)) != NULL) {
        if (!money_name_is_bill(entry->d_name) && strcmp(entry->d_name, "change.txt")) continue;
        char from[8192], to[8192];
        int a = snprintf(from, sizeof(from), "%s/%s", stage, entry->d_name);
        int b = snprintf(to, sizeof(to), "%s/%s", dir, entry->d_name);
        if (a <= 0 || (size_t)a >= sizeof(from) || b <= 0 ||
            (size_t)b >= sizeof(to) || rename(from, to) != 0) { rc = -1; break; }
    }
    if (closedir(dp) != 0) rc = -1;
    if (rc != 0 || money_sync_directory(dir) != 0 || money_sync_directory(stage) != 0) {
        rc = -1;
        goto rollback;
    }

    int publication = money_write_phase(txn, "committed\n");
    if (publication >= 0 && changed) *changed = 1;
    if (publication != 0) { rc = -1; goto rollback; }
    (void)money_recover_one_transaction(dir, txn); /* committed cleanup can be retried at startup */
    return 0;

rollback:
    /* Never delete a backup unless restoration completed successfully. */
    if (money_recover_one_transaction(dir, txn) != 0)
        fprintf(stderr, "[R2 Reality] Money transaction recovery deferred; backup retained at %s\n", txn);
    return -1;
}

static int money_dir_balance(const char *dir, sqlite3_int64 *balance)
{
    int bills=money_bill_count(dir), change=money_change_cents(dir);
    if (bills<0 || change<0) return -1;
    if (balance) *balance=(sqlite3_int64)bills*100+change;
    return 0;
}
static void money_mirror_write(sqlite3_int64 cash, sqlite3_int64 bank)
{
    char dir[1200], path[1400], tmp[1500], legacy_cash[1500];
    money_dir_path(1,dir,sizeof(dir));
    if (ensure_dir_tree(dir)!=0) return;
    snprintf(path,sizeof(path),"%s/account.txt",dir);
    snprintf(tmp,sizeof(tmp),"%s.tmp.%ld",path,(long)getpid());
    FILE *fp=fopen(tmp,"w"); if (!fp) return;
    int bad=fprintf(fp,"cash=%.2f\nbank=%.2f\ntotal=%.2f\nDerived summary only; physical money files are authoritative.\n",
        cash/100.0,bank/100.0,(cash+bank)/100.0)<0;
    if (fclose(fp)!=0) bad=1;
    if (!bad && rename(tmp,path)!=0) bad=1;
    if (bad) (void)unlink(tmp);
    char wallet[1200], old_cash[1400];
    money_dir_path(0,wallet,sizeof(wallet));
    snprintf(old_cash,sizeof(old_cash),"%s/cash.txt",wallet);
    (void)unlink(old_cash);
    snprintf(legacy_cash,sizeof(legacy_cash),"%s/pockets/wallet/cash.txt",R2_ROOT);
    (void)unlink(legacy_cash);
    snprintf(legacy_cash,sizeof(legacy_cash),"%s/pockets/wallet",R2_ROOT);
    (void)rmdir(legacy_cash);
    snprintf(legacy_cash,sizeof(legacy_cash),"%s/pockets",R2_ROOT);
    (void)rmdir(legacy_cash);
}
static int money_read_locked(sqlite3_int64 *cash, sqlite3_int64 *bank)
{
    char wallet[1200], piggybank[1200];
    sqlite3_int64 c=0,b=0;
    money_dir_path(0,wallet,sizeof(wallet));
    money_dir_path(1,piggybank,sizeof(piggybank));
    if (money_dir_balance(wallet,&c)!=0 || money_dir_balance(piggybank,&b)!=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(reality_db,
        "UPDATE r2_money_account SET cash_cents=?,bank_cents=?,updated_at=CURRENT_TIMESTAMP WHERE id=1",
        -1,&st,NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, c);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, b);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1) rc = SQLITE_NOTFOUND;
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_DONE) return -1;
    if (cash) *cash=c;
    if (bank) *bank=b;
    return 0;
}
static int money_journal_clear(void)
{
    int rc = sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) return -1;
    rc = sqlite3_exec(reality_db, "DELETE FROM r2_money_transfer_journal WHERE id=1",
                      NULL, NULL, NULL);
    if (rc == SQLITE_OK && sqlite3_changes(reality_db) == 1)
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    else if (rc == SQLITE_OK)
        rc = SQLITE_CONSTRAINT;
    if (rc != SQLITE_OK) (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    return rc == SQLITE_OK ? 0 : -1;
}

/* Exact journal readback inside its owned transaction; triggers must not
   change the receipt's original balances or publication phase. */
static int money_journal_matches(sqlite3_int64 old_cash, sqlite3_int64 old_bank,
                                 sqlite3_int64 new_cash, sqlite3_int64 new_bank,
                                 const char *operation, const char *phase)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT 1 FROM r2_money_transfer_journal WHERE id=1 "
        "AND typeof(old_cash_cents)='integer' AND old_cash_cents=?1 "
        "AND typeof(old_bank_cents)='integer' AND old_bank_cents=?2 "
        "AND typeof(new_cash_cents)='integer' AND new_cash_cents=?3 "
        "AND typeof(new_bank_cents)='integer' AND new_bank_cents=?4 "
        "AND typeof(operation)='text' AND operation COLLATE BINARY=?5 "
        "AND typeof(phase)='text' AND phase COLLATE BINARY=?6;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, old_cash);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, old_bank);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, new_cash);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 4, new_bank);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 5, operation, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 6, phase, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int matches = rc == SQLITE_ROW && sqlite3_step(st) == SQLITE_DONE;
    return sqlite3_finalize(st) == SQLITE_OK && matches;
}

static int money_journal_begin(sqlite3_int64 old_cash, sqlite3_int64 old_bank,
                               sqlite3_int64 new_cash, sqlite3_int64 new_bank,
                               const char *operation)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return -1;
    int rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_money_transfer_journal(id,old_cash_cents,old_bank_cents,new_cash_cents,new_bank_cents,operation,phase) "
        "VALUES(1,?,?,?,?,?,'pending')", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, old_cash);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, old_bank);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, new_cash);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 4, new_bank);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_text(st, 5, operation ? operation : "transfer", -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (st) sqlite3_finalize(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1 &&
        money_journal_matches(old_cash, old_bank, new_cash, new_bank,
                              operation ? operation : "transfer", "pending"))
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    else if (rc == SQLITE_DONE)
        rc = SQLITE_CONSTRAINT;
    if (rc != SQLITE_OK) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    return 0;
}

static int money_journal_mark_committed(sqlite3_int64 old_cash, sqlite3_int64 old_bank,
                                         sqlite3_int64 new_cash, sqlite3_int64 new_bank,
                                         const char *operation)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return -1;
    int rc = money_journal_matches(old_cash, old_bank, new_cash, new_bank,
                                  operation, "pending")
        ? sqlite3_prepare_v2(reality_db,
            "UPDATE r2_money_transfer_journal SET phase='committed' WHERE id=1 AND phase='pending'",
            -1, &st, NULL) : SQLITE_CONSTRAINT;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (st) sqlite3_finalize(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1 &&
        money_journal_matches(old_cash, old_bank, new_cash, new_bank,
                              operation, "committed"))
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    else rc = SQLITE_ERROR;
    if (rc != SQLITE_OK) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    return 0;
}

static const char money_authority_sql[] =
    "INSERT INTO r2_reality_meta(key,value) VALUES('initial_cash_seeded','1') "
    "ON CONFLICT(key) DO UPDATE SET value='1';"
    "INSERT INTO r2_reality_meta(key,value) VALUES('money_files_authoritative','1') "
    "ON CONFLICT(key) DO UPDATE SET value='1';";

/* Until this transaction commits, the startup journal owns both balances. */
static int money_finish_legacy_materialization(void)
{
    if (exec_sql("BEGIN IMMEDIATE") != 0) return -1;
    int rc = exec_sql(money_authority_sql);
    if (rc == 0) rc = exec_sql(
        "DELETE FROM r2_money_transfer_journal WHERE id=1 "
        "AND operation='legacy_materialization' AND phase='pending'");
    if (rc == 0 && sqlite3_changes(reality_db) != 1) rc = -1;
    if (rc == 0) rc = exec_sql("COMMIT");
    if (rc != 0) (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    return rc;
}

/* Resolve a durable two-directory transfer intent before trusting balances. */
static int money_journal_recover(int *was_committed)
{
    sqlite3_stmt *st = NULL;
    sqlite3_int64 old_cash = 0, old_bank = 0, new_cash = 0, new_bank = 0;
    char phase[24] = {0};
    int legacy_materialization = 0, receipt = 0;
    if (was_committed) *was_committed = 0;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT old_cash_cents,old_bank_cents,new_cash_cents,new_bank_cents,phase,operation "
        "FROM r2_money_transfer_journal WHERE id=1", -1, &st, NULL);
    if (rc != SQLITE_OK) return -1;
    rc = sqlite3_step(st);
    if (rc == SQLITE_DONE) { sqlite3_finalize(st); return 0; }
    if (rc != SQLITE_ROW) { sqlite3_finalize(st); return -1; }
    old_cash = sqlite3_column_int64(st, 0);
    old_bank = sqlite3_column_int64(st, 1);
    new_cash = sqlite3_column_int64(st, 2);
    new_bank = sqlite3_column_int64(st, 3);
    const unsigned char *p = sqlite3_column_text(st, 4);
    snprintf(phase, sizeof(phase), "%s", p ? (const char *)p : "");
    const unsigned char *operation = sqlite3_column_text(st, 5);
    legacy_materialization = operation &&
        sqlite3_column_bytes(st, 5) == (int)strlen("legacy_materialization") &&
        strcmp((const char *)operation, "legacy_materialization") == 0;
    receipt = operation && sqlite3_column_bytes(st, 5) == (int)strlen("receipt") &&
        strcmp((const char *)operation, "receipt") == 0;
    sqlite3_finalize(st);

    if (receipt && (old_cash < 0 || new_cash <= old_cash || new_cash > 100000000LL ||
                    old_bank < 0 || old_bank > 100000000LL || new_bank != old_bank))
        return -1;
    if (legacy_materialization && strcmp(phase, "pending")) return -1;
    if (!strcmp(phase, "pending")) {
        char wallet[1200], piggybank[1200];
        money_dir_path(0, wallet, sizeof(wallet));
        money_dir_path(1, piggybank, sizeof(piggybank));
        sqlite3_int64 target_cash = legacy_materialization ? new_cash : old_cash;
        sqlite3_int64 target_bank = legacy_materialization ? new_bank : old_bank;
        if (target_cash < 0 || target_bank < 0 ||
            target_cash > 100000000LL || target_bank > 100000000LL) return -1;
        if (receipt) {
            /* The outer receipt owns only the wallet. Resolve the inner
               directory journal before determining whether a restore is
               required; a pre-publication rejection may have changed nothing. */
            sqlite3_int64 actual = -1;
            rc = money_recover_transactions(wallet);
            if (rc == 0) rc = money_dir_balance(wallet, &actual);
            if (rc == 0 && actual != target_cash)
                rc = money_set_dir_balance(wallet, target_cash, NULL);
        } else {
            rc = money_set_dir_balance(wallet, target_cash, NULL);
        }
#ifdef R2_MONEY_TEST_FAILURE_INJECTION
        if (rc == 0 && legacy_materialization &&
            getenv("R2_TEST_MONEY_MIGRATION_INTERRUPT_AFTER_WALLET")) return -1;
#endif
        if (rc != 0 || (!receipt && money_set_dir_balance(piggybank, target_bank, NULL) != 0) ||
            money_read_locked(NULL, NULL) != 0) {
            fprintf(stderr, "[R2 Money] Pending transfer recovery failed; durable journal retained for retry.\n");
            return -1;
        }
        return legacy_materialization ? money_finish_legacy_materialization()
                                      : money_journal_clear();
    }
    if (strcmp(phase, "committed")) return -1;
    if (was_committed) *was_committed = 1;
    if (receipt) {
        char wallet[1200];
        money_dir_path(0, wallet, sizeof(wallet));
        if (money_recover_transactions(wallet) != 0) return -1;
    }
    /* Physical files remain authoritative; this refreshes the derived SQLite summary. */
    if (money_read_locked(NULL, NULL) != 0) return -1;
    return money_journal_clear();
}

static int money_initialize_files(int previously_seeded)
{
    char wallet[1200], piggybank[1200];
    money_dir_path(0, wallet, sizeof(wallet));
    money_dir_path(1, piggybank, sizeof(piggybank));
    if (ensure_dir_tree(wallet) != 0 || ensure_dir_tree(piggybank) != 0) return -1;
    if (money_journal_recover(NULL) != 0) return -1;
    if (money_recover_transactions(wallet) != 0 || money_recover_transactions(piggybank) != 0) return -1;

    int wb = money_bill_count(wallet), bb = money_bill_count(piggybank);
    int wc = money_change_cents(wallet), bc = money_change_cents(piggybank);
    if (wb < 0 || bb < 0 || wc < 0 || bc < 0) return -1;

    int physical_authoritative = 0;
    sqlite3_stmt *meta = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT value FROM r2_reality_meta WHERE key='money_files_authoritative'",
        -1, &meta, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(meta);
        if (rc == SQLITE_ROW) {
            const unsigned char *value = sqlite3_column_text(meta, 0);
            physical_authoritative = value && !strcmp((const char *)value, "1");
            rc = SQLITE_OK;
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_OK;
        }
    }
    if (meta) sqlite3_finalize(meta);
    if (rc != SQLITE_OK) return -1;

    if (wb == 0 && bb == 0 && wc == 0 && bc == 0) {
        if (physical_authoritative) {
            /* Once physical files have been authoritative, an empty wallet
               remains empty. A stale SQLite summary must never respawn cash. */
        } else if (!previously_seeded) {
            if (money_set_dir_balance(wallet, 500, NULL) != 0) return -1;
        } else {
            /* First migration from a legacy database only: preserve its
               remaining balance before physical files become authoritative. */
            sqlite3_stmt *st = NULL;
            rc = sqlite3_prepare_v2(reality_db,
                "SELECT cash_cents,bank_cents FROM r2_money_account WHERE id=1",
                -1, &st, NULL);
            if (rc == SQLITE_OK) {
                rc = sqlite3_step(st);
                if (rc == SQLITE_ROW) rc = SQLITE_OK;
            }
            if (rc != SQLITE_OK) {
                if (st) sqlite3_finalize(st);
                return -1;
            }
            sqlite3_int64 cash = sqlite3_column_int64(st, 0);
            sqlite3_int64 bank = sqlite3_column_int64(st, 1);
            sqlite3_finalize(st);
            if (cash < 0 || bank < 0 || cash > 100000000LL || bank > 100000000LL ||
                money_journal_begin(0, 0, cash, bank, "legacy_materialization") != 0)
                return -1;
            return money_journal_recover(NULL);
        }
    }
    return exec_sql(money_authority_sql);
}

/* Move only generated mirror files when upgrading the old room-local layout.
 * User-created files are left untouched; SQLite remains the source of truth. */
static int migrate_mirror_directory(const char *old_dir, const char *new_dir)
{
    DIR *dir = opendir(old_dir);
    if (!dir) return errno == ENOENT ? 0 : -1;
    struct dirent *entry;
    int result = 0;
    while ((entry = readdir(dir)) != NULL) {
        size_t n = strlen(entry->d_name);
        if (n < 7 || strcmp(entry->d_name + n - 7, ".r2item") != 0) continue;
        char old_path[2048], new_path[2048];
        int a = snprintf(old_path, sizeof(old_path), "%s/%s", old_dir, entry->d_name);
        int b = snprintf(new_path, sizeof(new_path), "%s/%s", new_dir, entry->d_name);
        if (a <= 0 || (size_t)a >= sizeof(old_path) || b <= 0 || (size_t)b >= sizeof(new_path)) {
            result = -1; continue;
        }
        if (access(new_path, F_OK) == 0) {
            /* A same-name destination is not proof that the old file is a
               duplicate. Preserve both copies rather than silently deleting
               potentially newer or user-relevant legacy state. The old
               directory intentionally remains if this collision persists. */
            fprintf(stderr,
                "[R2 Reality] Preserving legacy mirror %s; destination already exists at %s.\n",
                old_path, new_path);
        } else if (rename(old_path, new_path) != 0) result = -1;
    }
    closedir(dir);
    (void)rmdir(old_dir); /* Never recursively delete user-created content. */
    return result;
}

static int make_room_dirs(void)
{
    char room[1024], shelf[1100], box[1100], pockets[1100], wallet[1200];
    char fridge[1100], piggybank[1100], diary[1100];
    char old_pockets[1200], old_wallet[1200], old_room_pockets[1200], old_room_wallet[1200];
    char old_fridge[1200], old_toy_box[1200];
    snprintf(room,sizeof(room),"%s/room",R2_ROOT); snprintf(shelf,sizeof(shelf),"%s/shelf",room);
    snprintf(box,sizeof(box),"%s/box",room); snprintf(pockets,sizeof(pockets),"%s/Pockets",R2_ROOT);
    snprintf(wallet,sizeof(wallet),"%s/Wallet",pockets);
    snprintf(fridge,sizeof(fridge),"%s/fridge",R2_ROOT); snprintf(piggybank,sizeof(piggybank),"%s/piggybank",room);
    snprintf(old_pockets,sizeof(old_pockets),"%s/pockets",R2_ROOT);
    snprintf(old_wallet,sizeof(old_wallet),"%s/pockets/wallet",R2_ROOT);
    snprintf(old_room_pockets,sizeof(old_room_pockets),"%s/room/pockets",R2_ROOT);
    snprintf(old_room_wallet,sizeof(old_room_wallet),"%s/room/wallet",R2_ROOT);
    snprintf(old_fridge,sizeof(old_fridge),"%s/room/fridge",R2_ROOT);
    snprintf(old_toy_box,sizeof(old_toy_box),"%s/room/toy_box",R2_ROOT);
    snprintf(diary,sizeof(diary),"%s",R2_DIARY_DIR);
    if(ensure_dir_tree(R2_ROOT)||ensure_dir_tree(R2_HOME)||ensure_dir_tree(diary)||ensure_dir_tree(room)||
       ensure_dir_tree(shelf)||ensure_dir_tree(box)||ensure_dir_tree(pockets)||ensure_dir_tree(wallet)||
       ensure_dir_tree(fridge)||ensure_dir_tree(piggybank)) {
        fprintf(stderr, "[R2 Reality] Could not create room/shelf/box directories under %s\n", R2_ROOT);
        return -1;
    }
    if (migrate_mirror_directory(old_pockets, pockets) != 0 ||
        migrate_mirror_directory(old_wallet, wallet) != 0 ||
        migrate_mirror_directory(old_room_pockets, pockets) != 0 ||
        migrate_mirror_directory(old_room_wallet, wallet) != 0 ||
        migrate_mirror_directory(old_fridge, fridge) != 0 ||
        migrate_mirror_directory(old_toy_box, box) != 0) {
        fprintf(stderr, "[R2 Reality] Could not migrate one or more old mirror directories.\n");
        return -1;
    }
    /* Remove the obsolete lowercase parent only if it is now empty. */
    (void)rmdir(old_pockets);
    char food_xml[1200];
    snprintf(food_xml, sizeof(food_xml), "%s/food_metrics.xml", room);
    if (access(food_xml, F_OK) != 0) {
        FILE *fp = fopen(food_xml, "w");
        if (fp) {
            fputs("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                  "<foods>\n"
                  "  <!-- Add one explicitly configured food per line. fullness is 0..100; energy is optional. -->\n"
                  "</foods>\n", fp);
            fclose(fp);
        }
    }
    return 0;
}

/* The original append-only text mirror and structured Life Log are two
 * independent destinations. A committed source row retains the exact
 * occurrence and the remaining destination acknowledgements. Ordinary
 * bridge calls also stage their text append here so they cannot overtake
 * or corrupt a partially written reserved block. */
#define FACTUAL_REPLAY_BATCH 16

typedef struct {
    int64_t id;
    char key[33];
    R2LogOccurrence occurrence;
    char *type, *summary, *details;
    int remember, reserved;
    int mirror_done, log_done;
    int64_t offset, device, inode;
} FactualDelivery;

static void factual_delivery_free(FactualDelivery *d)
{
    free(d->type);
    free(d->summary);
    free(d->details);
    *d = (FactualDelivery){0};
}

static int factual_bind_text(sqlite3_stmt *st, int col, const char *value)
{
    return value ? sqlite3_bind_text(st, col, value, -1, SQLITE_TRANSIENT)
                 : sqlite3_bind_null(st, col);
}

/* Returns zero only after a checked COMMIT of the caller's own transaction. */
static int factual_finish_owned(int valid)
{
    if (valid && sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK)
        return 0;
    if (!sqlite3_get_autocommit(reality_db))
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    return -1;
}

/* Caller owns the authoritative Reality write transaction. A failure to
 * retain the exact event must abort the affected native operation. */
static int factual_stage_owned(const char *type, const char *summary,
                              const char *details, int needs_log, int remember)
{
    if (!reality_db || sqlite3_get_autocommit(reality_db) ||
        !type || !*type || strlen(type) > 128 ||
        !summary || !*summary || (needs_log && strlen(summary) > 8192) ||
        (needs_log != 0 && needs_log != 1) || (remember != 0 && remember != 1))
        return -1;
    unsigned char bytes[16];
    static const char hex[] = "0123456789abcdef";
    char key[33];
    sqlite3_randomness(sizeof(bytes), bytes);
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        key[2*i] = hex[bytes[i] >> 4];
        key[2*i+1] = hex[bytes[i] & 15];
    }
    key[32] = 0;
    R2LogOccurrence o;
    r2_log_capture_occurrence(&o);
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_reality_factual_outbox(delivery_key,event_type,summary,details,"
        "utc_time,local_time,monotonic_ms,session_id,remember,log_done) "
        "VALUES(?,?,?,?,?,?,?,?,?,?)", -1, &st, NULL);
#define FACTUAL_BIND_ARGS() do { \
    if (rc == SQLITE_OK) rc = factual_bind_text(st, 1, key); \
    if (rc == SQLITE_OK) rc = factual_bind_text(st, 2, type); \
    if (rc == SQLITE_OK) rc = factual_bind_text(st, 3, summary); \
    if (rc == SQLITE_OK) rc = factual_bind_text(st, 4, details); \
    if (rc == SQLITE_OK) rc = factual_bind_text(st, 5, o.utc); \
    if (rc == SQLITE_OK) rc = factual_bind_text(st, 6, o.local); \
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 7, o.monotonic_ms); \
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 8, o.session_id); \
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 9, remember); \
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 10, !needs_log); \
} while (0)
    FACTUAL_BIND_ARGS();
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (valid) {
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT 1 FROM r2_reality_factual_outbox WHERE delivery_key=?1 COLLATE BINARY "
            "AND event_type=?2 COLLATE BINARY AND summary=?3 COLLATE BINARY "
            "AND details IS ?4 COLLATE BINARY AND utc_time=?5 COLLATE BINARY "
            "AND local_time=?6 COLLATE BINARY AND monotonic_ms=?7 AND session_id=?8 "
            "AND remember=?9 AND log_done=?10 AND mirror_done=0 "
            "AND start_offset IS NULL AND device IS NULL AND inode IS NULL", -1, &st, NULL);
        FACTUAL_BIND_ARGS();
        valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
                sqlite3_step(st) == SQLITE_DONE;
        if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    }
#undef FACTUAL_BIND_ARGS
    return valid ? 0 : -1;
}

static int factual_stagef_owned(const char *type, const char *summary,
                               const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *details = NULL;
    int length = vasprintf(&details, format, args);
    va_end(args);
    if (length < 0) return -1;
    int rc = factual_stage_owned(type, summary, details, 1, 1);
    free(details);
    return rc;
}

static int factual_read_text(sqlite3_stmt *st, int col, char **out, int nullable)
{
    if (nullable && sqlite3_column_type(st, col) == SQLITE_NULL) {
        *out = NULL;
        return 0;
    }
    if (sqlite3_column_type(st, col) != SQLITE_TEXT) return -1;
    const unsigned char *value = sqlite3_column_text(st, col);
    int length = sqlite3_column_bytes(st, col);
    if (!value || length < 0 || strlen((const char *)value) != (size_t)length)
        return -1;
    *out = strdup((const char *)value);
    return *out ? 0 : -1;
}

static int factual_read_fixed(sqlite3_stmt *st, int col, char *out, size_t capacity)
{
    if (sqlite3_column_type(st, col) != SQLITE_TEXT) return -1;
    const unsigned char *value = sqlite3_column_text(st, col);
    int length = sqlite3_column_bytes(st, col);
    if (!value || length <= 0 || (size_t)length >= capacity ||
        strlen((const char *)value) != (size_t)length) return -1;
    memcpy(out, value, (size_t)length + 1);
    return 0;
}

/* Mirror order is strict. Structured delivery can visit later exact keys
 * after one destination failure; the source cursor only controls fairness,
 * never whether a pending row is retained. */
static int factual_load_locked(int mirror, int64_t after, FactualDelivery *d)
{
    *d = (FactualDelivery){0};
    if (!reality_db || !sqlite3_get_autocommit(reality_db)) return -1;
    sqlite3_stmt *st = NULL;
    const char *sql = mirror
        ? "SELECT id,delivery_key,event_type,summary,details,utc_time,local_time,"
          "monotonic_ms,session_id,remember,start_offset,device,inode,mirror_done,log_done "
          "FROM r2_reality_factual_outbox WHERE mirror_done=0 ORDER BY id LIMIT 1"
        : "SELECT id,delivery_key,event_type,summary,details,utc_time,local_time,"
          "monotonic_ms,session_id,remember,start_offset,device,inode,mirror_done,log_done "
          "FROM r2_reality_factual_outbox WHERE log_done=0 AND id>? ORDER BY id LIMIT 1";
    int rc = sqlite3_prepare_v2(reality_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK && !mirror) rc = sqlite3_bind_int64(st, 1, after);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (rc == SQLITE_ROW) {
        d->id = sqlite3_column_int64(st, 0);
        d->occurrence.monotonic_ms = sqlite3_column_int64(st, 7);
        d->occurrence.session_id = sqlite3_column_int64(st, 8);
        d->remember = sqlite3_column_int(st, 9);
        d->reserved = sqlite3_column_type(st, 10) != SQLITE_NULL;
        d->offset = sqlite3_column_int64(st, 10);
        d->device = sqlite3_column_int64(st, 11);
        d->inode = sqlite3_column_int64(st, 12);
        d->mirror_done = sqlite3_column_int(st, 13);
        d->log_done = sqlite3_column_int(st, 14);
        int valid = sqlite3_column_type(st, 13) == SQLITE_INTEGER &&
            sqlite3_column_type(st, 14) == SQLITE_INTEGER &&
            (d->mirror_done == 0 || d->mirror_done == 1) &&
            (d->log_done == 0 || d->log_done == 1) &&
            (mirror ? d->mirror_done == 0 : d->log_done == 0) && sqlite3_column_type(st, 0) == SQLITE_INTEGER && d->id > 0 &&
            sqlite3_column_type(st, 7) == SQLITE_INTEGER && d->occurrence.monotonic_ms >= 0 &&
            sqlite3_column_type(st, 8) == SQLITE_INTEGER && d->occurrence.session_id >= 0 &&
            sqlite3_column_type(st, 9) == SQLITE_INTEGER &&
            (d->remember == 0 || d->remember == 1) &&
            (d->reserved ? sqlite3_column_type(st, 10) == SQLITE_INTEGER && d->offset >= 0 &&
                           sqlite3_column_type(st, 11) == SQLITE_INTEGER &&
                           sqlite3_column_type(st, 12) == SQLITE_INTEGER
                         : sqlite3_column_type(st, 11) == SQLITE_NULL &&
                           sqlite3_column_type(st, 12) == SQLITE_NULL) &&
            factual_read_fixed(st, 1, d->key, sizeof(d->key)) == 0 &&
            strlen(d->key) == 32 && strspn(d->key, "0123456789abcdef") == 32 &&
            factual_read_text(st, 2, &d->type, 0) == 0 && *d->type &&
            factual_read_text(st, 3, &d->summary, 0) == 0 && *d->summary &&
            factual_read_text(st, 4, &d->details, 1) == 0 &&
            factual_read_fixed(st, 5, d->occurrence.utc, sizeof(d->occurrence.utc)) == 0 &&
            factual_read_fixed(st, 6, d->occurrence.local, sizeof(d->occurrence.local)) == 0;
        if (valid && sqlite3_step(st) == SQLITE_DONE) result = 1;
    }
    if (sqlite3_finalize(st) != SQLITE_OK) result = -1;
    if (result != 1) factual_delivery_free(d);
    return result;
}

static int factual_bind_identity(sqlite3_stmt *st, const FactualDelivery *d)
{
    int rc = sqlite3_bind_int64(st, 1, d->id);
    if (rc == SQLITE_OK) rc = factual_bind_text(st, 2, d->key);
    return rc;
}

/* A destination receipt is retired only when both destinations are
 * acknowledged. The delete and its checked acknowledgement share a write. */
static int factual_ack_locked(const FactualDelivery *d, int mirror)
{
    if (!reality_db || sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK)
        return -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT mirror_done,log_done FROM r2_reality_factual_outbox WHERE id=?1 AND delivery_key=?2",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = factual_bind_identity(st, d);
    int old_mirror = -1, old_log = -1;
    if (rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_column_type(st, 0) == SQLITE_INTEGER &&
        sqlite3_column_type(st, 1) == SQLITE_INTEGER) {
        old_mirror = sqlite3_column_int(st, 0);
        old_log = sqlite3_column_int(st, 1);
        if (sqlite3_step(st) != SQLITE_DONE) old_mirror = -1;
    }
    if (sqlite3_finalize(st) != SQLITE_OK ||
        (old_mirror != 0 && old_mirror != 1) || (old_log != 0 && old_log != 1) ||
        (mirror ? old_mirror : old_log) != 0)
        return factual_finish_owned(0);
    st = NULL;
    rc = sqlite3_prepare_v2(reality_db, mirror
        ? "UPDATE r2_reality_factual_outbox SET mirror_done=1 WHERE id=?1 AND delivery_key=?2 AND mirror_done=0 AND log_done=?3"
        : "UPDATE r2_reality_factual_outbox SET log_done=1 WHERE id=?1 AND delivery_key=?2 AND log_done=0 AND mirror_done=?3",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = factual_bind_identity(st, d);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, mirror ? old_log : old_mirror);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    int both = 0;
    if (valid) {
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT mirror_done,log_done FROM r2_reality_factual_outbox WHERE id=?1 AND delivery_key=?2",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = factual_bind_identity(st, d);
        valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
            sqlite3_column_type(st, 0) == SQLITE_INTEGER &&
            sqlite3_column_type(st, 1) == SQLITE_INTEGER &&
            sqlite3_column_int(st, 0) == (mirror ? 1 : old_mirror) &&
            sqlite3_column_int(st, 1) == (mirror ? old_log : 1);
        if (valid) {
            both = sqlite3_column_int(st, 0) == 1 && sqlite3_column_int(st, 1) == 1;
            valid = sqlite3_step(st) == SQLITE_DONE;
        }
        if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    }
    if (valid && both) {
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "DELETE FROM r2_reality_factual_outbox WHERE id=?1 AND delivery_key=?2 AND mirror_done=1 AND log_done=1",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = factual_bind_identity(st, d);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
        if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
        if (valid) {
            st = NULL;
            rc = sqlite3_prepare_v2(reality_db,
                "SELECT 1 FROM r2_reality_factual_outbox WHERE id=?1 OR delivery_key=?2",
                -1, &st, NULL);
            if (rc == SQLITE_OK) rc = factual_bind_identity(st, d);
            valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_DONE;
            if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
        }
    }
    return factual_finish_owned(valid);
}

/* Persist an exact offset and inode before writing any bytes. A later
 * restart must not reserve a second offset for the same occurrence. */
static int factual_reserve_locked(FactualDelivery *d, const struct stat *state)
{
    if (d->reserved)
        return d->device == (int64_t)state->st_dev &&
               d->inode == (int64_t)state->st_ino ? 0 : -1;
    if (state->st_size < 0 ||
        sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK)
        return -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "UPDATE r2_reality_factual_outbox SET start_offset=?3,device=?4,inode=?5 "
        "WHERE id=?1 AND delivery_key=?2 AND mirror_done=0 AND start_offset IS NULL",
        -1, &st, NULL);
#define FACTUAL_RESERVATION_ARGS() do { \
    if (rc == SQLITE_OK) rc = factual_bind_identity(st, d); \
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, (int64_t)state->st_size); \
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 4, (int64_t)state->st_dev); \
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, (int64_t)state->st_ino); \
} while (0)
    FACTUAL_RESERVATION_ARGS();
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (valid) {
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT 1 FROM r2_reality_factual_outbox WHERE id=?1 AND delivery_key=?2 "
            "AND mirror_done=0 AND start_offset=?3 AND device=?4 AND inode=?5",
            -1, &st, NULL);
        FACTUAL_RESERVATION_ARGS();
        valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
                sqlite3_step(st) == SQLITE_DONE;
        if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    }
#undef FACTUAL_RESERVATION_ARGS
    if (factual_finish_owned(valid) != 0) return -1;
    d->reserved = 1;
    d->offset = (int64_t)state->st_size;
    d->device = (int64_t)state->st_dev;
    d->inode = (int64_t)state->st_ino;
    return 0;
}

static int factual_mirror_prefix(int fd, int64_t start, const char *record,
                                 size_t length, size_t *present)
{
    struct stat state;
    if (fstat(fd, &state) != 0 || start < 0 ||
        (int64_t)(off_t)start != start || state.st_size < (off_t)start)
        return -1;
    uintmax_t available = (uintmax_t)(state.st_size - (off_t)start);
    *present = available < length ? (size_t)available : length;
    char buffer[8192];
    for (size_t done = 0; done < *present;) {
        size_t chunk = *present - done;
        if (chunk > sizeof(buffer)) chunk = sizeof(buffer);
        ssize_t n = pread(fd, buffer, chunk, (off_t)start + (off_t)done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || memcmp(buffer, record + done, (size_t)n) != 0)
            return -1;
        done += (size_t)n;
    }
    return 0;
}

static int factual_mirror_one_locked(FactualDelivery *d)
{
    char directory[1200];
    int n = snprintf(directory, sizeof(directory), "%s/log", R2_ROOT);
    if (n <= 0 || (size_t)n >= sizeof(directory) || ensure_dir_tree(directory) != 0)
        return -1;
    char *record = NULL;
    int length = d->details && *d->details
        ? asprintf(&record, "[%s] [%s] %s\n  Details: %s\n\n",
                   d->occurrence.local, d->type, d->summary, d->details)
        : asprintf(&record, "[%s] [%s] %s\n\n",
                   d->occurrence.local, d->type, d->summary);
    if (length < 0) return -1;
    int dir = open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int fd = dir >= 0 ? openat(dir, "log.txt",
        O_RDWR | O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0666) : -1;
    int result = -1;
    struct stat state, named, opened_dir, named_dir;
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) != 0 ||
        fstat(fd, &state) != 0 || !S_ISREG(state.st_mode) || fsync(dir) != 0 ||
        factual_reserve_locked(d, &state) != 0)
        goto done;
    size_t present;
    if (factual_mirror_prefix(fd, d->offset, record, (size_t)length, &present) != 0)
        goto done;
#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_FACTUAL_STOP_AFTER_MIRROR_PREFIX")) {
        /* Retain a real partial prefix at the persisted offset. */
        if (present == 0 && length > 1) {
            ssize_t written = write(fd, record, (size_t)length / 2);
            if (written > 0) (void)fsync(fd);
        }
        goto done;
    }
#endif
    while (present < (size_t)length) {
        ssize_t written = write(fd, record + present, (size_t)length - present);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) goto done;
        present += (size_t)written;
    }
    if (fsync(fd) != 0 ||
        factual_mirror_prefix(fd, d->offset, record, (size_t)length, &present) != 0 ||
        present != (size_t)length ||
        fstat(fd, &state) != 0 ||
        fstatat(dir, "log.txt", &named, AT_SYMLINK_NOFOLLOW) != 0 ||
        fstat(dir, &opened_dir) != 0 || lstat(directory, &named_dir) != 0 ||
        !S_ISREG(named.st_mode) || !S_ISDIR(named_dir.st_mode) ||
        state.st_dev != named.st_dev || state.st_ino != named.st_ino ||
        opened_dir.st_dev != named_dir.st_dev || opened_dir.st_ino != named_dir.st_ino)
        goto done;
    /* Preserve file lock through the checked close and source ACK. */
    int guard = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (guard < 0) goto done;
    int closed = close(fd);
    fd = guard;
    if (closed != 0) goto done;
    result = factual_ack_locked(d, 1);
done:
    if (fd >= 0) (void)close(fd);
    if (dir >= 0) (void)close(dir);
    free(record);
    return result;
}

static int factual_mirror_replay_locked(void)
{
    for (int i = 0; i < FACTUAL_REPLAY_BATCH; ++i) {
        FactualDelivery d;
        int found = factual_load_locked(1, 0, &d);
        if (found <= 0) return found;
        int rc = factual_mirror_one_locked(&d);
        factual_delivery_free(&d);
        if (rc != 0) return -1;
    }
    return 0;
}

static void factual_delivery_replay(void)
{
    pthread_mutex_lock(&factual_replay_lock);
    pthread_mutex_lock(&reality_lock);
    int mirror = reality_db ? factual_mirror_replay_locked() : -1;
    pthread_mutex_unlock(&reality_lock);
    if (mirror != 0)
        fprintf(stderr, "[R2 Reality] Factual text delivery remains pending.\n");

    /* The ordinary memory writer must not run while Reality's owner lock
     * is held. The retained key and replay mutex fence the independent ACK. */
    if (r2_log_is_initialized()) {
        for (int i = 0; i < FACTUAL_REPLAY_BATCH; ++i) {
            FactualDelivery d;
            pthread_mutex_lock(&reality_lock);
            int found = factual_load_locked(0, factual_log_cursor, &d);
            pthread_mutex_unlock(&reality_lock);
            if (found <= 0) {
                if (found == 0) factual_log_cursor = 0;
                else fprintf(stderr, "[R2 Reality] Factual Life Log pending row could not be read.\n");
                break;
            }
            factual_log_cursor = d.id;
            int64_t event = r2_log_save_reality_once(d.key, &d.occurrence,
                d.type, d.summary, d.details, d.remember);
            if (event > 0) {
                pthread_mutex_lock(&reality_lock);
                int ack = factual_ack_locked(&d, 0);
                pthread_mutex_unlock(&reality_lock);
                if (ack != 0)
                    fprintf(stderr, "[R2 Reality] Factual Life Log acknowledgement remains pending.\n");
            } else {
                fprintf(stderr, "[R2 Reality] Factual Life Log delivery remains pending.\n");
            }
            factual_delivery_free(&d);
        }
    }
    pthread_mutex_unlock(&factual_replay_lock);
}

/* Ordinary callers already committed their domain change. Preserve their
 * existing structured bridge, but use the same ordered mirror owner so
 * no direct append can overtake an unfinished reserved record. */
static void append_factual_log_file_locked(const char *type, const char *summary,
                                            const char *details)
{
    if (!reality_db || sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "[R2 Reality] Could not stage factual text event.\n");
        return;
    }
    int valid = factual_stage_owned(type && *type ? type : "world_event",
        summary && *summary ? summary : "(no summary)", details, 0, 0) == 0;
    if (factual_finish_owned(valid) != 0 || factual_mirror_replay_locked() != 0)
        fprintf(stderr, "[R2 Reality] Could not finish factual text event.\n");
}

static void append_factual_log_file(const char *type, const char *summary,
                                   const char *details)
{
    pthread_mutex_lock(&reality_lock);
    append_factual_log_file_locked(type, summary, details);
    pthread_mutex_unlock(&reality_lock);
}

static void bridge_event(const char *type, const char *summary, const char *details,
                         int remember, int diary)
{
    /* The plain-text /log/log.txt and the structured Life Log are factual
       chronology. The private diary is reserved for reflection, not routine
       world events such as eating. */
    append_factual_log_file(type, summary, details);
    if (r2_log_is_initialized())
        r2_log_event_with_memory(R2_LOG_WORLD, type, summary, details,
                                 "Reality.c", remember);
    else if (remember)
        r2_save_memory(summary, "world");
    if (diary && r2_diary_active())
        r2_diary_write(summary);
}

static void bridge_eventf(const char *type, const char *summary, int remember,
                          int diary, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *details = NULL;
    int length = vasprintf(&details, format, args);
    va_end(args);
    if (length < 0) {
        fprintf(stderr, "[R2 Reality] Could not allocate complete details for '%s'.\n", type);
        return;
    }
    bridge_event(type, summary, details, remember, diary);
    free(details);
}

static int bind_text(sqlite3_stmt *st, int n, const char *s)
{
    return sqlite3_bind_text(st, n, s ? s : "", -1, SQLITE_TRANSIENT) == SQLITE_OK ? 0 : -1;
}
/* These helpers are used only while holding reality_lock. A caller owns
 * a transaction only after a successful BEGIN; do not roll back another
 * operation's transaction when that BEGIN failed. */
static int reality_begin_write_locked(void)
{
    return reality_ready && reality_db &&
        sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK;
}

static int reality_finish_write_locked(int verified)
{
    if (verified && sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK)
        return 0;
    if (!sqlite3_get_autocommit(reality_db))
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    return -1;
}

static int reality_text_matches(sqlite3_stmt *st, int col, const char *expected)
{
    if (!expected) return sqlite3_column_type(st, col) == SQLITE_NULL;
    if (sqlite3_column_type(st, col) != SQLITE_TEXT) return 0;
    const unsigned char *value = sqlite3_column_text(st, col);
    size_t bytes = strlen(expected);
    return value && (size_t)sqlite3_column_bytes(st, col) == bytes &&
        !memcmp(value, expected, bytes);
}

static int reality_integer_matches(sqlite3_stmt *st, int col, sqlite3_int64 expected)
{
    return sqlite3_column_type(st, col) == SQLITE_INTEGER &&
        sqlite3_column_int64(st, col) == expected;
}

/* Caller owns reality_lock and a write transaction. */
static int write_self_fact_locked(const char *key, const char *value, const char *evidence)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(reality_db,"INSERT INTO r2_reality_self_facts(key,value,evidence) VALUES(?,?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value,evidence=excluded.evidence,updated_at=CURRENT_TIMESTAMP",-1,&st,NULL);
    if (rc == SQLITE_OK && (bind_text(st, 1, key) != 0 ||
                            bind_text(st, 2, value) != 0 ||
                            bind_text(st, 3, evidence) != 0))
        rc = SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int verified = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    if (st) sqlite3_finalize(st);
    st = NULL;
    if (verified) {
        verified = sqlite3_prepare_v2(reality_db,
            "SELECT key,value,evidence FROM r2_reality_self_facts WHERE key=?",
            -1, &st, NULL) == SQLITE_OK &&
            bind_text(st, 1, key) == 0 && sqlite3_step(st) == SQLITE_ROW &&
            reality_text_matches(st, 0, key) &&
            reality_text_matches(st, 1, value) &&
            reality_text_matches(st, 2, evidence ? evidence : "") &&
            sqlite3_step(st) == SQLITE_DONE;
    }
    if (st) sqlite3_finalize(st);
    return verified;
}

static int reality_home_state = 1;
static int reality_is_home(void)
{
    return __atomic_load_n(&reality_home_state, __ATOMIC_ACQUIRE);
}
static int container_is_portable(const char *container)
{
    return container && (!strcasecmp(container, "pockets") || !strcasecmp(container, "wallet"));
}
static int container_accessible(const char *container)
{
    return container_is_portable(container) || reality_is_home();
}


/* Human-inspectable mirrors follow the real hierarchy: room storage stays
 * under room/, pockets and fridge are siblings of room/, and wallet is inside
 * Pockets/. SQLite remains canonical for tracked objects; mirror files are projections. */
static void item_slug(const char *name, char *out, size_t cap)
{
    size_t j = 0;
    for (size_t i = 0; name && name[i] && j + 1 < cap; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (isalnum(ch)) out[j++] = (char)tolower(ch);
        else if ((ch == ' ' || ch == '-' || ch == '_') && j && out[j-1] != '_')
            out[j++] = '_';
    }
    while (j && out[j-1] == '_') --j;
    if (!j && cap > 1) { snprintf(out, cap, "item"); return; }
    out[j] = '\0';
}

/* An unrecognized or non-regular file is occupied but is never ours. */
static int mirror_read_name(const char *path, char **name, int *fridge_projection)
{
    *name = NULL;
    if (fridge_projection) *fridge_projection = 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? 1 : -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }
    FILE *fp = fdopen(fd, "r");
    if (!fp) { close(fd); return -1; }
    char *line = NULL;
    size_t capacity = 0;
    ssize_t size = getline(&line, &capacity, fp);
    int result = -1;
    if (size > 6 && line[size - 1] == '\n' &&
        !memcmp(line, "name=", 5) && !memchr(line, '\0', (size_t)size)) {
        *name = strndup(line + 5, (size_t)size - 6);
        if (*name) {
            result = 0;
            if (fridge_projection && getline(&line, &capacity, fp) >= 0)
                *fridge_projection = !strcmp(line, "r2_projection=fridge\n");
        }
    }
    free(line);
    fclose(fp);
    return result;
}

static int mirror_owner_state(const char *path, const char *name)
{
    char *owner = NULL;
    int result = mirror_read_name(path, &owner, NULL);
    if (result == 0 && sqlite3_stricmp(owner, name) != 0) result = -1;
    free(owner);
    return result;
}

static uint64_t mirror_name_hash(const char *name)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        unsigned char byte = *p >= 'A' && *p <= 'Z' ? *p + ('a' - 'A') : *p;
        hash = (hash ^ byte) * UINT64_C(1099511628211);
    }
    return hash;
}

static int inventory_mirror_path(const char *folder, const char *name, char *path,
                                 size_t capacity, int for_write)
{
    if (!name || !*name || strchr(name, '\n')) return -1;
    char slug[249];
    item_slug(name, slug, sizeof(slug));
    int n = snprintf(path, capacity, "%s/%s.r2item", folder, slug);
    if (n <= 0 || (size_t)n >= capacity) return -1;
    int primary = mirror_owner_state(path, name);
    if (primary == 0) return 0;

    char alternate[2048];
    n = snprintf(alternate, sizeof(alternate), "%s/%.231s~%016" PRIx64 ".r2item",
                 folder, slug, mirror_name_hash(name));
    if (n <= 0 || (size_t)n >= sizeof(alternate) || (size_t)n >= capacity) return -1;
    int secondary = mirror_owner_state(alternate, name);
    if (secondary == 0 || (for_write && primary < 0 && secondary == 1)) {
        memcpy(path, alternate, (size_t)n + 1);
        return 0;
    }
    if (for_write && primary == 1) return 0;
    return for_write ? -1 : 1;
}

static int mirror_path(const char *name, const char *container, char *path,
                       size_t capacity, int for_write)
{
    const char *relative = NULL;
    if (!strcasecmp(container, "room")) relative = "/room";
    else if (!strcasecmp(container, "shelf")) relative = "/room/shelf";
    else if (!strcasecmp(container, "box") || !strcasecmp(container, "toy box"))
        relative = "/room/box";
    else if (!strcasecmp(container, "pockets")) relative = "/Pockets";
    else if (!strcasecmp(container, "wallet")) relative = "/Pockets/Wallet";
    else return 1; /* Other named containers remain database-only. */
    char folder[1400];
    int n = snprintf(folder, sizeof(folder), "%s%s", R2_ROOT, relative);
    if (n <= 0 || (size_t)n >= sizeof(folder)) return -1;
    return inventory_mirror_path(folder, name, path, capacity, for_write);
}

static void mirror_remove(const char *name, const char *container)
{
    char path[2048];
    if (mirror_path(name, container, path, sizeof(path), 0) == 0)
        (void)unlink(path);
}

/* Reserve a separate short sibling name even when the projection leaf is at
 * the filesystem's filename limit. Keep normal creation permissions. */
static FILE *mirror_create_temporary(const char *path, char *temporary, size_t capacity)
{
    const char *leaf = strrchr(path, '/');
    if (!leaf) return NULL;
    static unsigned long serial;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        unsigned long next = __atomic_add_fetch(&serial, 1, __ATOMIC_RELAXED);
        int n = snprintf(temporary, capacity, "%.*s/.r2item.%ld.%lu.tmp",
                         (int)(leaf - path), path, (long)getpid(), next);
        if (n <= 0 || (size_t)n >= capacity) return NULL;
        int fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd < 0 && errno == EEXIST) continue;
        if (fd < 0) return NULL;
        FILE *fp = fdopen(fd, "w");
        if (!fp) { close(fd); unlink(temporary); }
        return fp;
    }
    return NULL;
}

static int mirror_write(const char *name, const char *description,
                        int quantity, const char *container)
{
    char path[2048], temp[2100];
    int p = mirror_path(name, container, path, sizeof(path), 1);
    if (p == 1) return 0;
    if (p != 0) return -1;
    FILE *fp = mirror_create_temporary(path, temp, sizeof(temp));
    if (!fp) return -1;
    int failed = fprintf(fp, "name=%s\ndescription=%s\nquantity=%d\ncontainer=%s\n",
                         name, description ? description : "", quantity, container) < 0;
    if (fclose(fp) != 0) failed = 1;
    if (!failed && rename(temp, path) != 0) failed = 1;
    if (failed) { unlink(temp); return -1; }
    return 0;
}



/* The room format stores one complete food tag per line. The attribute
 * strings point into that owned line so names and evidence keep every byte. */
typedef struct {
    char *line;
    const char *name;
    const char *ingredients;
    const char *taste;
    double fullness;
    double energy;
} R2FoodMetric;

static int parse_food_metric(char *line, int *in_comment, R2FoodMetric *metric)
{
    char *p = line;
    for (;;) {
        while (isspace((unsigned char)*p)) ++p;
        if (!*in_comment && strncmp(p, "<!--", 4)) break;
        if (!*in_comment) p += 4;
        char *end = strstr(p, "-->");
        *in_comment = !end;
        if (!end) return 0;
        p = end + 3;
    }
    if (strncasecmp(p, "<food", 5) || !isspace((unsigned char)p[5])) {
        const char *comment = strstr(p, "<!--");
        if (comment && !strstr(comment + 4, "-->")) *in_comment = 1;
        return 0;
    }
    p += 5;
    char *name = NULL, *full = NULL, *energy = NULL, *ingredients = NULL, *taste = NULL;
    for (;;) {
        while (isspace((unsigned char)*p)) ++p;
        if (*p == '>' || (p[0] == '/' && p[1] == '>')) break;
        char *key = p;
        while (isalnum((unsigned char)*p) || *p == '_' || *p == '-' ||
               *p == ':' || *p == '.') ++p;
        size_t key_len = (size_t)(p - key);
        while (isspace((unsigned char)*p)) ++p;
        if (!key_len || *p != '=') return 0;
        ++p;
        while (isspace((unsigned char)*p)) ++p;
        if (*p != '"' && *p != '\'') return 0;
        char quote = *p++;
        char *end = strchr(p, quote);
        if (!end) return 0;
        *end = '\0';
        char **value = NULL;
        if (key_len == 4 && !strncasecmp(key, "name", key_len)) value = &name;
        else if (key_len == 8 && !strncasecmp(key, "fullness", key_len)) value = &full;
        else if (key_len == 6 && !strncasecmp(key, "energy", key_len)) value = &energy;
        else if (key_len == 11 && !strncasecmp(key, "ingredients", key_len)) value = &ingredients;
        else if (key_len == 5 && !strncasecmp(key, "taste", key_len)) value = &taste;
        if (value) {
            if (*value) return 0;
            *value = p;
        }
        p = end + 1;
    }
    const char *comment = strstr(p + (*p == '/' ? 2 : 1), "<!--");
    if (comment && !strstr(comment + 4, "-->")) *in_comment = 1;
    if (!name || !*name) return 0;
    *metric = (R2FoodMetric){
        .name = name, .ingredients = ingredients ? ingredients : "",
        .taste = taste ? taste : "", .fullness = -1.0
    };
    if (full) {
        char *end = NULL;
        double value = strtod(full, &end);
        if (end != full && !*end && isfinite(value) && value >= 0.0 && value <= 100.0) {
            metric->fullness = value;
            metric->energy = value * 0.1;
        }
    }
    if (energy && metric->fullness >= 0.0) {
        char *end = NULL;
        double value = strtod(energy, &end);
        if (end != energy && !*end && isfinite(value) && value >= 0.0 && value <= 100.0)
            metric->energy = value;
    }
    return 1;
}

static int load_food_metric(const char *food, R2FoodMetric *metric)
{
    *metric = (R2FoodMetric){.ingredients = "", .taste = "", .fullness = -1.0};
    FILE *fp = fopen(R2_ROOT "/room/food_metrics.xml", "r");
    if (!fp) return errno == ENOENT ? 0 : -1;
    char *line = NULL;
    size_t capacity = 0;
    int in_comment = 0;
    int result = 0;
    ssize_t length;
    while ((length = getline(&line, &capacity, fp)) >= 0) {
        R2FoodMetric candidate;
        if (memchr(line, '\0', (size_t)length)) { result = -1; break; }
        if (!parse_food_metric(line, &in_comment, &candidate) ||
            strcasecmp(candidate.name, food)) continue;
        if (candidate.fullness < 0.0 && result > 0) continue;
        free(metric->line);
        candidate.line = line;
        *metric = candidate;
        line = NULL;
        capacity = 0;
        result = 1;
        if (metric->fullness >= 0.0) break;
    }
    if (metric->fullness < 0.0 && !feof(fp)) result = -1;
    if (fclose(fp) != 0) result = -1;
    free(line);
    if (result < 0) {
        free(metric->line);
        *metric = (R2FoodMetric){.ingredients = "", .taste = "", .fullness = -1.0};
    }
    return result;
}

static int food_metric(const char *food, double *fullness, double *energy)
{
    R2FoodMetric metric;
    int found = load_food_metric(food, &metric);
    int valid = found > 0 && metric.fullness >= 0.0;
    if (valid) {
        if (fullness) *fullness = metric.fullness;
        if (energy) *energy = metric.energy;
    }
    free(metric.line);
    return valid ? 0 : -1;
}

static char *food_metrics_context(void)
{
    FILE *fp = fopen(R2_ROOT "/room/food_metrics.xml", "r");
    if (!fp) return errno == ENOENT ? strdup("No food metric file is available.\n") : NULL;
    char *out = NULL;
    size_t out_size = 0;
    FILE *output = open_memstream(&out, &out_size);
    if (!output) { fclose(fp); return NULL; }
    char *line = NULL;
    size_t capacity = 0;
    int in_comment = 0, seen = 0, failed = 0;
    ssize_t length;
    while ((length = getline(&line, &capacity, fp)) >= 0) {
        R2FoodMetric metric;
        if (memchr(line, '\0', (size_t)length)) { failed = 1; break; }
        if (!parse_food_metric(line, &in_comment, &metric) || metric.fullness < 0.0) continue;
        if (fprintf(output,
                    "%s: fullness %.1f/100, energy bonus %.1f; ingredients: %s; sensory description: %s\n",
                    metric.name, metric.fullness, metric.energy,
                    *metric.ingredients ? metric.ingredients : "not specified",
                    *metric.taste ? metric.taste : "not specified") < 0) {
            failed = 1;
            break;
        }
        seen = 1;
    }
    if (!feof(fp)) failed = 1;
    if (!seen && fputs("No food metrics are configured in room/food_metrics.xml.\n", output) < 0)
        failed = 1;
    free(line);
    if (fclose(fp) != 0) failed = 1;
    if (fclose(output) != 0) failed = 1;
    if (failed) { free(out); return NULL; }
    return out;
}

/* Stored world time is decimal text, not a value to coerce with SQLite CAST.
 * Keep reads and increments on the same exact integer representation. */
static int read_world_elapsed_locked(sqlite3_int64 *out)
{
    sqlite3_stmt *st = NULL;
    int rc = reality_db ? sqlite3_prepare_v2(reality_db,
        "SELECT value FROM r2_reality_meta WHERE key='world_elapsed_seconds'",
        -1, &st, NULL) : SQLITE_MISUSE;
    int valid = 0;
    sqlite3_int64 result = 0;
    if (rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_column_type(st, 0) == SQLITE_TEXT) {
        const unsigned char *value = sqlite3_column_text(st, 0);
        int bytes = sqlite3_column_bytes(st, 0);
        valid = value && bytes > 0;
        for (int i = 0; valid && i < bytes; ++i) {
            int digit = value[i] - '0';
            if (digit < 0 || digit > 9 || result > (INT64_MAX - digit) / 10)
                valid = 0;
            else
                result = result * 10 + digit;
        }
        if (valid) valid = sqlite3_step(st) == SQLITE_DONE;
    }
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (!valid) return -1;
    *out = result;
    return 0;
}

static int update_hunger_locked(double elapsed)
{
    if (!reality_db || !isfinite(elapsed) || elapsed >= 0x1p63) return -1;
    if (elapsed < 0.0) elapsed = 0.0;
    sqlite3_int64 previous_elapsed = 0;
    sqlite3_int64 increment = (sqlite3_int64)llround(elapsed);
    if (read_world_elapsed_locked(&previous_elapsed) != 0 ||
        increment > INT64_MAX - previous_elapsed) return -1;
    sqlite3_int64 expected_elapsed = previous_elapsed + increment;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT hunger, seconds_since_meal, sleepiness, energy, satisfaction FROM r2_reality_self WHERE id=1",
        -1, &st, NULL);
    if (rc != SQLITE_OK) return -1;
    rc = sqlite3_step(st);
    if (rc != SQLITE_ROW) { sqlite3_finalize(st); return -1; }
    for (int column = 0; column < 5; ++column) {
        int type = sqlite3_column_type(st, column);
        if (type != SQLITE_INTEGER && type != SQLITE_FLOAT) {
            sqlite3_finalize(st);
            return -1;
        }
    }
    double stored_hunger = sqlite3_column_double(st, 0);
    double stored_since_meal = sqlite3_column_double(st, 1);
    double stored_sleepiness = sqlite3_column_double(st, 2);
    double stored_energy = sqlite3_column_double(st, 3);
    double stored_satisfaction = sqlite3_column_double(st, 4);
    sqlite3_finalize(st);
    if (!isfinite(stored_hunger) || stored_hunger < 0.0 || stored_hunger > 100.0 ||
        !isfinite(stored_since_meal) || stored_since_meal < 0.0 ||
        !isfinite(stored_sleepiness) || stored_sleepiness < 0.0 || stored_sleepiness > 100.0 ||
        !isfinite(stored_energy) || stored_energy < 0.0 || stored_energy > 100.0 ||
        !isfinite(stored_satisfaction) || stored_satisfaction < 0.0 || stored_satisfaction > 150.0)
        return -1;
    double hunger = stored_hunger - elapsed * HUNGER_PER_SECOND;
    double since_meal = stored_since_meal + elapsed;
    double sleepiness = stored_sleepiness + elapsed * SLEEPINESS_PER_SECOND;
    double energy = stored_energy - elapsed * ENERGY_DRAIN_PER_SECOND;
    double satisfaction = stored_satisfaction - elapsed * SATIETY_PER_SECOND;
    if (!isfinite(hunger) || !isfinite(since_meal) || !isfinite(sleepiness) ||
        !isfinite(energy) || !isfinite(satisfaction)) return -1;
    if (hunger < 0.0) hunger = 0.0;
    if (satisfaction < 0.0) satisfaction = 0.0;
    if (satisfaction > 150.0) satisfaction = 150.0;
    if (sleepiness > 100.0) sleepiness = 100.0;
    if (energy < 0.0) energy = 0.0;
    st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "UPDATE r2_reality_self SET hunger=?, seconds_since_meal=?, sleepiness=?, energy=?, satisfaction=?, updated_at=CURRENT_TIMESTAMP WHERE id=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 1, hunger);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 2, since_meal);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 3, sleepiness);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 4, energy);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 5, satisfaction);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1) rc = SQLITE_NOTFOUND;
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_DONE) return -1;
    st = NULL;
    char elapsed_text[32];
    snprintf(elapsed_text, sizeof(elapsed_text), "%lld", (long long)expected_elapsed);
    rc = sqlite3_prepare_v2(reality_db,
        "UPDATE r2_reality_meta SET value=? WHERE key='world_elapsed_seconds'",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, elapsed_text, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1) rc = SQLITE_NOTFOUND;
    if (st) sqlite3_finalize(st);
    sqlite3_int64 persisted_elapsed = 0;
    return rc == SQLITE_DONE && read_world_elapsed_locked(&persisted_elapsed) == 0 &&
        persisted_elapsed == expected_elapsed ? 0 : -1;
}



/* Both runtime and startup account for an interval only when its actual
 * durable clock receipt matches. The caller owns the surrounding transaction. */
static int read_last_tick_locked(sqlite3_int64 *last)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT last_tick FROM r2_reality_self WHERE id=1", -1, &st, NULL);
    int valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_column_type(st, 0) == SQLITE_INTEGER;
    sqlite3_int64 value = valid ? sqlite3_column_int64(st, 0) : -1;
    if (valid) valid = value >= 0 && sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (!valid) return -1;
    *last = value;
    return 0;
}

static int insert_tick_locked(sqlite3_int64 last, sqlite3_int64 now)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_reality_ticks(previous_tick,current_tick,elapsed_seconds) VALUES(?,?,?)",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, last);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, now);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, now - last);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    sqlite3_int64 row = valid ? sqlite3_last_insert_rowid(reality_db) : 0;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (!valid) return -1;
    st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "SELECT previous_tick,current_tick,elapsed_seconds FROM r2_reality_ticks WHERE rowid=?",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, row);
    valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        reality_integer_matches(st, 0, last) &&
        reality_integer_matches(st, 1, now) &&
        reality_integer_matches(st, 2, now - last) &&
        sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    return valid ? 0 : -1;
}

static int write_last_tick_locked(sqlite3_int64 expected)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "UPDATE r2_reality_self SET last_tick=?, updated_at=CURRENT_TIMESTAMP WHERE id=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, expected);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    sqlite3_int64 actual = -1;
    return valid && read_last_tick_locked(&actual) == 0 && actual == expected ? 0 : -1;
}

static void sync_room_mirrors(void)
{
    if (!reality_db) return;
    pthread_mutex_lock(&reality_lock);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(reality_db,
        "SELECT name,description,quantity,container FROM r2_reality_objects ORDER BY id",
        -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char *name = sqlite3_column_text(st, 0);
            const unsigned char *description = sqlite3_column_text(st, 1);
            sqlite3_int64 quantity = sqlite3_column_int64(st, 2);
            const unsigned char *container = sqlite3_column_text(st, 3);
            if (!name || !container || quantity < 1 || quantity > INT_MAX ||
                strlen((const char *)name) != (size_t)sqlite3_column_bytes(st, 0) ||
                strlen((const char *)container) != (size_t)sqlite3_column_bytes(st, 3) ||
                (description && strlen((const char *)description) != (size_t)sqlite3_column_bytes(st, 1))) {
                fprintf(stderr, "[R2 Reality] A stored item could not be represented in its room mirror.\n");
                continue;
            }
            (void)mirror_write((const char *)name,
                description ? (const char *)description : "",
                (int)quantity, (const char *)container);
        }
    }
    if (st) sqlite3_finalize(st);
    pthread_mutex_unlock(&reality_lock);
}

/* Independent fridge database: fridge stock is not a room-object container. */
static int fridge_mirror_path(const char *name, char *path, size_t capacity,
                             int for_write)
{
    return inventory_mirror_path(R2_ROOT "/fridge", name, path, capacity, for_write);
}

static void fridge_mirror_remove(const char *name)
{
    char path[2048];
    if (fridge_mirror_path(name, path, sizeof(path), 0) == 0) (void)unlink(path);
}
static int fridge_mirror_write(const char *name, const char *description, int quantity,
                               double fullness, double energy)
{
    char path[2048], temp[2100];
    if (fridge_mirror_path(name, path, sizeof(path), 1) != 0) return -1;
    FILE *fp = mirror_create_temporary(path, temp, sizeof(temp));
    if (!fp) return -1;
    int failed = fprintf(fp, "name=%s\nr2_projection=fridge\ndescription=%s\nquantity=%d\ncontainer=fridge\nfullness=%.1f\nenergy=%.1f\n",
                         name, description ? description : "", quantity, fullness, energy) < 0;
    if (fclose(fp) != 0) failed = 1;
    if (!failed && rename(temp, path) != 0) failed = 1;
    if (failed) {
        (void)unlink(temp);
        return -1;
    }
    return 0;
}
static void fridge_mirror_write_warn(const char *name, const char *description,
                                     int quantity, double fullness, double energy,
                                     const char *operation)
{
    if (fridge_mirror_write(name, description, quantity, fullness, energy) != 0)
        fprintf(stderr,
                "[R2 Fridge] Database remains authoritative, but mirror update failed during %s for '%s'.\n",
                operation ? operation : "inventory update", name ? name : "(unknown)");
}

/* Empty inventory is a valid world state. Never manufacture food to
 * make the fridge appear populated: only explicit inventory additions may
 * change stock. Keep the helper so existing call sites retain their error
 * handling contract without silently creating a burger. */
static int fridge_seed_if_empty_locked(void)
{
    return fridge_db ? 0 : -1;
}
/* Remove only objects copied from the former automatic phantom-burger
 * stock. The exact legacy description is provenance; ordinary burgers and
 * all unrelated user inventory remain untouched. Caller holds reality_lock. */
static int remove_legacy_phantom_tracked_food(void)
{
    for (;;) {
        char name[REALITY_MAX_TEXT + 1] = {0};
        char container[REALITY_MAX_TEXT + 1] = {0};
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(reality_db,
            "SELECT name,container FROM r2_reality_objects "
            "WHERE description=? LIMIT 1", -1, &st, NULL);
        if (rc != SQLITE_OK) return -1;
        bind_text(st, 1,
            "Guaranteed filling burger generated because the fridge was empty");
        rc = sqlite3_step(st);
        if (rc == SQLITE_DONE) {
            sqlite3_finalize(st);
            return 0;
        }
        if (rc != SQLITE_ROW) {
            sqlite3_finalize(st);
            return -1;
        }
        const unsigned char *n = sqlite3_column_text(st, 0);
        const unsigned char *c = sqlite3_column_text(st, 1);
        int name_bytes = sqlite3_column_bytes(st, 0);
        int container_bytes = sqlite3_column_bytes(st, 1);
        if (!n || !c || name_bytes <= 0 || container_bytes <= 0 ||
            (size_t)name_bytes >= sizeof(name) ||
            (size_t)container_bytes >= sizeof(container)) {
            sqlite3_finalize(st);
            return -1;
        }
        memcpy(name, n, (size_t)name_bytes);
        memcpy(container, c, (size_t)container_bytes);
        sqlite3_finalize(st);

        mirror_remove(name, container);
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "DELETE FROM r2_reality_objects WHERE name=? COLLATE NOCASE "
            "AND description=?", -1, &st, NULL);
        if (rc == SQLITE_OK) {
            bind_text(st, 1, name);
            bind_text(st, 2,
                "Guaranteed filling burger generated because the fridge was empty");
            rc = sqlite3_step(st);
        }
        if (st) sqlite3_finalize(st);
        if (rc != SQLITE_DONE || sqlite3_changes(reality_db) != 1) return -1;
    }
}

static void fridge_sync_mirrors(void)
{
    if (!fridge_db) return;
    pthread_mutex_lock(&fridge_lock);
    char folder[1200];
    snprintf(folder, sizeof(folder), "%s/fridge", R2_ROOT);
    DIR *dir = opendir(folder);
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            size_t n = strlen(entry->d_name);
            if (n < 7 || strcmp(entry->d_name + n - 7, ".r2item")) continue;
            char path[1600], selected[2048];
            int length = snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
            if (length <= 0 || (size_t)length >= sizeof(path)) continue;
            char *name = NULL;
            int generated = 0;
            if (mirror_read_name(path, &name, &generated) == 0 && generated &&
                fridge_mirror_path(name, selected, sizeof(selected), 0) == 0 &&
                !strcmp(path, selected)) {
                sqlite3_stmt *lookup = NULL;
                int rc = sqlite3_prepare_v2(fridge_db,
                    "SELECT 1 FROM r2_fridge_items WHERE name=? COLLATE NOCASE",
                    -1, &lookup, NULL);
                if (rc == SQLITE_OK && bind_text(lookup, 1, name) == 0 &&
                    sqlite3_step(lookup) == SQLITE_DONE)
                    (void)unlink(path);
                sqlite3_finalize(lookup);
            }
            free(name);
        }
        closedir(dir);
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(fridge_db,
        "SELECT name,description,quantity,fullness,energy FROM r2_fridge_items ORDER BY name",
        -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const char *name = (const char *)sqlite3_column_text(st, 0);
            const char *description = (const char *)sqlite3_column_text(st, 1);
            sqlite3_int64 quantity = sqlite3_column_int64(st, 2);
            if (!name || quantity < 1 || quantity > INT_MAX ||
                strlen(name) != (size_t)sqlite3_column_bytes(st, 0) ||
                (description && strlen(description) != (size_t)sqlite3_column_bytes(st, 1))) {
                fprintf(stderr, "[R2 Fridge] A stored item could not be represented in its fridge mirror.\n");
                continue;
            }
            fridge_mirror_write_warn(name, description, (int)quantity,
                sqlite3_column_double(st, 3), sqlite3_column_double(st, 4), "startup sync");
        }
    }
    if (st) sqlite3_finalize(st);
    pthread_mutex_unlock(&fridge_lock);
}

static int fridge_column_exists(const char *column)
{
    sqlite3_stmt *st = NULL;
    int found = 0;
    if (sqlite3_prepare_v2(fridge_db, "PRAGMA table_info(r2_fridge_items)", -1,
                           &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char *name = sqlite3_column_text(st, 1);
            if (name && !strcasecmp((const char *)name, column)) {
                found = 1;
                break;
            }
        }
    }
    if (st) sqlite3_finalize(st);
    return found;
}

static int fridge_ensure_column(const char *column, const char *definition)
{
    if (fridge_column_exists(column)) return SQLITE_OK;
    char sql[512];
    int n = snprintf(sql, sizeof(sql),
                     "ALTER TABLE r2_fridge_items ADD COLUMN %s %s;",
                     column, definition);
    if (n < 0 || (size_t)n >= sizeof(sql)) return SQLITE_TOOBIG;
    return sqlite3_exec(fridge_db, sql, NULL, NULL, NULL);
}

/* Upgrade older fridge tables in place. Existing stock is retained; optional
   metadata is added with neutral defaults and old quantity aliases are copied
   only when the canonical quantity column did not previously exist. */
static int fridge_migrate_columns(void)
{
    int had_quantity = fridge_column_exists("quantity");
    const char *columns[][2] = {
        {"description", "TEXT"},
        {"quantity", "INTEGER NOT NULL DEFAULT 1"},
        /* Legacy rows without per-item nutrition must remain inventory, not
           gain fabricated nutritional values during migration. Unknown metrics
           use the same neutral 0/0 values as newly created fridge stock. */
        {"fullness", "REAL NOT NULL DEFAULT 0"},
        {"energy", "REAL NOT NULL DEFAULT 0"},
        {"ingredients", "TEXT"},
        {"taste", "TEXT"},
        {"updated_at", "TEXT NOT NULL DEFAULT ''"}
    };
    for (size_t i = 0; i < sizeof(columns) / sizeof(columns[0]); ++i) {
        if (fridge_ensure_column(columns[i][0], columns[i][1]) != SQLITE_OK)
            return SQLITE_ERROR;
    }

    if (!had_quantity) {
        if (fridge_column_exists("qty")) {
            if (sqlite3_exec(fridge_db,
                "UPDATE r2_fridge_items SET quantity=qty WHERE qty IS NOT NULL",
                NULL, NULL, NULL) != SQLITE_OK)
                return SQLITE_ERROR;
        } else if (fridge_column_exists("amount")) {
            if (sqlite3_exec(fridge_db,
                "UPDATE r2_fridge_items SET quantity=amount WHERE amount IS NOT NULL",
                NULL, NULL, NULL) != SQLITE_OK)
                return SQLITE_ERROR;
        }
    }
    /* Canonical quantity wins once it exists. Keep any retained legacy aliases
       synchronized so older readers and required NOT NULL constraints remain
       compatible after every future stock change. */
    if (fridge_column_exists("qty") && sqlite3_exec(fridge_db,
        "UPDATE r2_fridge_items SET qty=quantity", NULL, NULL, NULL) != SQLITE_OK)
        return SQLITE_ERROR;
    if (fridge_column_exists("amount") && sqlite3_exec(fridge_db,
        "UPDATE r2_fridge_items SET amount=quantity", NULL, NULL, NULL) != SQLITE_OK)
        return SQLITE_ERROR;
    if (sqlite3_exec(fridge_db,
        "UPDATE r2_fridge_items SET updated_at=CURRENT_TIMESTAMP "
        "WHERE updated_at IS NULL OR updated_at='';",
        NULL, NULL, NULL) != SQLITE_OK)
        return SQLITE_ERROR;
    return SQLITE_OK;
}

/* A legacy memory-only installation can contain structured fridge stock.
 * Read the source through a separate read-only connection. Free-form memories
 * about food have no inventory authority. */
static int fridge_import_legacy_stock(const char *path)
{
    sqlite3 *source = NULL;
    sqlite3_stmt *rows = NULL, *insert = NULL;
    int rc = sqlite3_open_v2(path, &source, SQLITE_OPEN_READONLY, NULL);
    if (rc != SQLITE_OK) goto done;
    rc = sqlite3_busy_timeout(source, 5000);
    if (rc != SQLITE_OK) goto done;
    rc = sqlite3_prepare_v2(source,
        "SELECT 1 FROM sqlite_master WHERE type='table' AND name='r2_fridge_items' COLLATE NOCASE",
        -1, &rows, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(rows);
    sqlite3_finalize(rows);
    rows = NULL;
    if (rc == SQLITE_DONE) { rc = SQLITE_OK; goto done; }
    if (rc != SQLITE_ROW) goto done;

    /* Pick fixed legacy aliases using their actual column names. */
    const char *columns[] = {"name", "description", "quantity", "fullness", "energy",
                             "ingredients", "taste", "updated_at"};
    const char *expressions[] = {NULL, "NULL", NULL, "0", "0", "NULL", "NULL", "NULL"};
    for (size_t i = 0; i < sizeof(columns) / sizeof(columns[0]); ++i) {
        if (sqlite3_table_column_metadata(source, "main", "r2_fridge_items",
                columns[i], NULL, NULL, NULL, NULL, NULL) == SQLITE_OK)
            expressions[i] = columns[i];
    }
    if (!expressions[2]) {
        if (sqlite3_table_column_metadata(source, "main", "r2_fridge_items",
                "qty", NULL, NULL, NULL, NULL, NULL) == SQLITE_OK)
            expressions[2] = "qty";
        else if (sqlite3_table_column_metadata(source, "main", "r2_fridge_items",
                "amount", NULL, NULL, NULL, NULL, NULL) == SQLITE_OK)
            expressions[2] = "amount";
    }
    if (!expressions[0] || !expressions[2]) { rc = SQLITE_SCHEMA; goto done; }

    char *sql = sqlite3_mprintf("SELECT %s,%s,%s,%s,%s,%s,%s,%s FROM r2_fridge_items",
        expressions[0], expressions[1], expressions[2], expressions[3],
        expressions[4], expressions[5], expressions[6], expressions[7]);
    if (!sql) { rc = SQLITE_NOMEM; goto done; }
    rc = sqlite3_prepare_v2(source, sql, -1, &rows, NULL);
    sqlite3_free(sql);
    if (rc == SQLITE_OK)
        rc = sqlite3_prepare_v2(fridge_db,
            "INSERT INTO r2_fridge_items(name,description,quantity,fullness,energy,ingredients,taste,updated_at) "
            "VALUES(?1,?2,?3,COALESCE(?4,0),COALESCE(?5,0),?6,?7,"
            "COALESCE(NULLIF(?8,''),CURRENT_TIMESTAMP))", -1, &insert, NULL);
    while (rc == SQLITE_OK && (rc = sqlite3_step(rows)) == SQLITE_ROW) {
        const char *name = (const char *)sqlite3_column_text(rows, 0);
        sqlite3_int64 quantity = sqlite3_column_int64(rows, 2);
        if (!name || !*name || strlen(name) != (size_t)sqlite3_column_bytes(rows, 0) ||
            sqlite3_column_type(rows, 2) != SQLITE_INTEGER || quantity < 1 || quantity > INT_MAX) {
            rc = SQLITE_CORRUPT;
            break;
        }
        rc = SQLITE_OK;
        for (int i = 0; rc == SQLITE_OK && i < 8; ++i)
            rc = sqlite3_bind_value(insert, i + 1, sqlite3_column_value(rows, i));
        if (rc == SQLITE_OK) rc = sqlite3_step(insert);
        if (rc == SQLITE_DONE && sqlite3_changes(fridge_db) != 1) rc = SQLITE_CONSTRAINT;
        if (rc == SQLITE_DONE) rc = sqlite3_reset(insert);
    }
    if (rc == SQLITE_DONE) rc = SQLITE_OK;
done:
    sqlite3_finalize(insert);
    sqlite3_finalize(rows);
    sqlite3_close(source);
    return rc;
}

static int fridge_migrate_schema(const char *legacy_path)
{
    int rc = sqlite3_exec(fridge_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) return rc;
    int already_owned = sqlite3_table_column_metadata(fridge_db, "main",
        "r2_fridge_items", NULL, NULL, NULL, NULL, NULL, NULL) == SQLITE_OK;
    rc = sqlite3_exec(fridge_db,
        "CREATE TABLE IF NOT EXISTS r2_fridge_items(name TEXT PRIMARY KEY COLLATE NOCASE,description TEXT,quantity INTEGER NOT NULL CHECK(quantity>0),fullness REAL NOT NULL DEFAULT 0,energy REAL NOT NULL DEFAULT 0,ingredients TEXT,taste TEXT,updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_fridge_meta(key TEXT PRIMARY KEY,value TEXT NOT NULL);"
        "INSERT OR IGNORE INTO r2_fridge_meta(key,value) VALUES('schema_version','1');",
        NULL, NULL, NULL);
    if (rc == SQLITE_OK) rc = fridge_migrate_columns();
    /* An existing dedicated table, even if empty, owns stock. Retrying a
       migration after consuming stock cannot resurrect the old quantities. */
    if (rc == SQLITE_OK && !already_owned && legacy_path)
        rc = fridge_import_legacy_stock(legacy_path);
    if (rc == SQLITE_OK)
        rc = sqlite3_exec(fridge_db, "COMMIT", NULL, NULL, NULL);
    if (rc != SQLITE_OK)
        (void)sqlite3_exec(fridge_db, "ROLLBACK", NULL, NULL, NULL);
    return rc;
}

static int fridge_init(void)
{
    char path[1200];
    snprintf(path, sizeof(path), "%s/r2_fridge.db", R2_HOME);
    pthread_mutex_lock(&fridge_lock);
    int rc = sqlite3_open_v2(path, &fridge_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Fridge] Cannot open %s: %s\n", path, fridge_db ? sqlite3_errmsg(fridge_db) : "unknown error");
        if (fridge_db) sqlite3_close(fridge_db);
        fridge_db = NULL;
        pthread_mutex_unlock(&fridge_lock);
        return -1;
    }
    rc = sqlite3_busy_timeout(fridge_db, 5000);
    if (rc == SQLITE_OK)
        rc = sqlite3_exec(fridge_db, "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;",
                          NULL, NULL, NULL);
    if (rc == SQLITE_OK) {
        const char *legacy = access(R2_DIARY_DATABASE, F_OK) == 0 ? R2_DIARY_DATABASE : NULL;
        rc = fridge_migrate_schema(legacy);
    }
    /* Remove only stock created by the former automatic-refill behavior.
       Real user-entered inventory and all unrelated food are preserved. */
    if (rc == SQLITE_OK && sqlite3_exec(fridge_db,
        "DELETE FROM r2_fridge_items WHERE description='Guaranteed filling burger generated because the fridge was empty'",
        NULL, NULL, NULL) != SQLITE_OK) rc = SQLITE_ERROR;
    if (rc == SQLITE_OK && fridge_seed_if_empty_locked() != 0) rc = SQLITE_ERROR;
    pthread_mutex_unlock(&fridge_lock);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Fridge] Could not initialize fridge schema.\n");
        /* A failed init must not leave a live handle behind: Reality init
           may be retried, and shutdown must not inherit a half-open fridge. */
        pthread_mutex_lock(&fridge_lock);
        if (fridge_db) {
            (void)sqlite3_close_v2(fridge_db);
            fridge_db = NULL;
        }
        pthread_mutex_unlock(&fridge_lock);
        return -1;
    }
    return 0;
}
void r2_fridge_shutdown(void)
{
    pthread_mutex_lock(&fridge_lock);
    if (fridge_db) {
        sqlite3_wal_checkpoint_v2(fridge_db, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL);
        sqlite3_close(fridge_db);
        fridge_db = NULL;
    }
    pthread_mutex_unlock(&fridge_lock);
}
char *r2_fridge_list(void)
{
    char *out = NULL;
    size_t length = 0;
    FILE *stream = open_memstream(&out, &length);
    if (!stream) return NULL;

    pthread_mutex_lock(&fridge_lock);
    sqlite3_stmt *st = NULL;
    int rc = fridge_db && fridge_seed_if_empty_locked() == 0
        ? sqlite3_prepare_v2(fridge_db,
            "SELECT name,description,quantity,fullness,energy FROM r2_fridge_items ORDER BY name",
            -1, &st, NULL) : SQLITE_ERROR;
    int failed = rc != SQLITE_OK;
    while (!failed && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        const char *name = (const char *)sqlite3_column_text(st, 0);
        const char *desc = (const char *)sqlite3_column_text(st, 1);
        if ((name ? strlen(name) != (size_t)sqlite3_column_bytes(st, 0)
                  : sqlite3_column_type(st, 0) != SQLITE_NULL) ||
            (desc ? strlen(desc) != (size_t)sqlite3_column_bytes(st, 1)
                  : sqlite3_column_type(st, 1) != SQLITE_NULL)) {
            failed = 1;
            break;
        }
        failed = fprintf(stream, "%s — %s; quantity=%d; fullness=%.1f/100; energy=%.1f\n",
            name ? name : "unknown", desc ? desc : "", sqlite3_column_int(st, 2),
            sqlite3_column_double(st, 3), sqlite3_column_double(st, 4)) < 0;
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&fridge_lock);
    if (fclose(stream) != 0) failed = 1;
    if (failed || rc != SQLITE_DONE) {
        free(out);
        return NULL;
    }
    if (length > 0) return out;
    free(out);
    return strdup("(fridge is empty; no food is stocked)\n");
}
char *r2_fridge_context(void)
{
    if (r2_reality_is_initialized() && !reality_is_home())
        return strdup("FRIDGE INACCESSIBLE: R2 is away from home. He must return home to access fridge stock.");
    char *items = r2_fridge_list();
    if (!items) return NULL;
    char *out = NULL;
    if (asprintf(&out, "FRIDGE (separate persistent database; physically at home and accessible only while R2 is home):\n%sOnly listed stock exists. When the fridge is empty, it stays empty until an explicit inventory addition or storage action occurs; do not imagine or claim replacement food.", items) < 0)
        out = NULL;
    free(items);
    return out;
}
/* Older fridge databases may retain required qty/amount aliases after the
 * canonical quantity column is added. Keep those aliases populated on both
 * insert and conflict-update paths so upgrades remain writable. */
static int fridge_insert_item_compat(const char *name, const char *description,
                                     int quantity, double fullness, double energy,
                                     const char *ingredients, const char *taste,
                                     int replace_quantity)
{
    const int has_qty = fridge_column_exists("qty");
    const int has_amount = fridge_column_exists("amount");
    char sql[2048];
    size_t used = 0;
    int n = snprintf(sql, sizeof(sql),
        "INSERT INTO r2_fridge_items(name,description,quantity,fullness,energy,ingredients,taste");
    if (n < 0 || (size_t)n >= sizeof(sql)) return SQLITE_TOOBIG;
    used = (size_t)n;
    if (has_qty) {
        n = snprintf(sql + used, sizeof(sql) - used, ",qty");
        if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;
        used += (size_t)n;
    }
    if (has_amount) {
        n = snprintf(sql + used, sizeof(sql) - used, ",amount");
        if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;
        used += (size_t)n;
    }
    n = snprintf(sql + used, sizeof(sql) - used, ") VALUES(?,?,?,?,?,?,?");
    if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;
    used += (size_t)n;
    if (has_qty) {
        n = snprintf(sql + used, sizeof(sql) - used, ",?");
        if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;
        used += (size_t)n;
    }
    if (has_amount) {
        n = snprintf(sql + used, sizeof(sql) - used, ",?");
        if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;
        used += (size_t)n;
    }
    const char *quantity_expr = replace_quantity ? "excluded.quantity"
        : "r2_fridge_items.quantity+excluded.quantity";
    n = snprintf(sql + used, sizeof(sql) - used,
        ") ON CONFLICT(name) DO UPDATE SET quantity=%s,"
        "description=excluded.description,fullness=excluded.fullness,energy=excluded.energy,"
        "ingredients=excluded.ingredients,taste=excluded.taste,", quantity_expr);
    if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;
    used += (size_t)n;
    if (has_qty) {
        n = snprintf(sql + used, sizeof(sql) - used, "qty=%s,", quantity_expr);
        if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;
        used += (size_t)n;
    }
    if (has_amount) {
        n = snprintf(sql + used, sizeof(sql) - used, "amount=%s,", quantity_expr);
        if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;
        used += (size_t)n;
    }
    n = snprintf(sql + used, sizeof(sql) - used, "updated_at=CURRENT_TIMESTAMP");
    if (n < 0 || (size_t)n >= sizeof(sql) - used) return SQLITE_TOOBIG;

    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(fridge_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) {
        int i = 1;
        rc = bind_text(st, i++, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = bind_text(st, i++, description ? description : "") == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, i++, quantity);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, fullness);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, energy);
        if (rc == SQLITE_OK) rc = bind_text(st, i++, ingredients ? ingredients : "") == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = bind_text(st, i++, taste ? taste : "") == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK && has_qty) rc = sqlite3_bind_int(st, i++, quantity);
        if (rc == SQLITE_OK && has_amount) rc = sqlite3_bind_int(st, i++, quantity);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
    }
    if (rc == SQLITE_DONE && sqlite3_changes(fridge_db) != 1)
        rc = SQLITE_CONSTRAINT;
    if (st) sqlite3_finalize(st);
    return rc;
}

static int fridge_change_one(const char *food, char *description, size_t description_cap,
                             int *old_quantity, double *fullness, double *energy,
                             char *ingredients, size_t ingredients_cap, char *taste, size_t taste_cap)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(fridge_db, "SELECT description,quantity,fullness,energy,ingredients,taste FROM r2_fridge_items WHERE name=? COLLATE NOCASE", -1, &st, NULL);
    if (rc != SQLITE_OK) return -1;
    if (bind_text(st, 1, food) != 0) {
        sqlite3_finalize(st);
        return -1;
    }
    rc = sqlite3_step(st);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(st);
        return -1;
    }
    const unsigned char *d = sqlite3_column_text(st, 0);
    if (description && description_cap) snprintf(description, description_cap, "%s", d ? (const char *)d : "");
    sqlite3_int64 stored_quantity = sqlite3_column_int64(st, 1);
    if (sqlite3_column_type(st, 1) != SQLITE_INTEGER ||
        stored_quantity < 1 || stored_quantity > INT_MAX) {
        sqlite3_finalize(st);
        return -1;
    }
    int qty = (int)stored_quantity;
    if (old_quantity) *old_quantity = qty;
    if (fullness) *fullness = sqlite3_column_double(st, 2);
    if (energy) *energy = sqlite3_column_double(st, 3);
    const unsigned char *ing = sqlite3_column_text(st, 4), *flavor = sqlite3_column_text(st, 5);
    if (ingredients && ingredients_cap) snprintf(ingredients, ingredients_cap, "%s", ing ? (const char *)ing : "");
    if (taste && taste_cap) snprintf(taste, taste_cap, "%s", flavor ? (const char *)flavor : "");
    sqlite3_finalize(st);
    if (qty <= 1) {
        if (sqlite3_prepare_v2(fridge_db, "DELETE FROM r2_fridge_items WHERE name=? COLLATE NOCASE", -1, &st, NULL) != SQLITE_OK) return -1;
    } else {
        char sql[512];
        size_t used = 0;
        int n = snprintf(sql, sizeof(sql), "UPDATE r2_fridge_items SET quantity=quantity-1");
        if (n < 0 || (size_t)n >= sizeof(sql)) return -1;
        used = (size_t)n;
        if (fridge_column_exists("qty")) {
            n = snprintf(sql + used, sizeof(sql) - used, ",qty=quantity-1");
            if (n < 0 || (size_t)n >= sizeof(sql) - used) return -1;
            used += (size_t)n;
        }
        if (fridge_column_exists("amount")) {
            n = snprintf(sql + used, sizeof(sql) - used, ",amount=quantity-1");
            if (n < 0 || (size_t)n >= sizeof(sql) - used) return -1;
            used += (size_t)n;
        }
        n = snprintf(sql + used, sizeof(sql) - used,
                     ",updated_at=CURRENT_TIMESTAMP WHERE name=? COLLATE NOCASE");
        if (n < 0 || (size_t)n >= sizeof(sql) - used) return -1;
        if (sqlite3_prepare_v2(fridge_db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    }
    rc = bind_text(st, 1, food) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
    if (rc == SQLITE_DONE && sqlite3_changes(fridge_db) != 1)
        rc = SQLITE_NOTFOUND;
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : -1;
}
static int fridge_add_item_internal(const char *name, const char *description, int quantity,
                       double fullness, double energy, const char *ingredients, const char *taste)
{
    if (!name || !*name || strlen(name) > REALITY_MAX_TEXT || !fridge_db ||
        quantity < 1 || !isfinite(fullness) || !isfinite(energy) ||
        fullness < 0.0 || fullness > 100.0 ||
        energy < 0.0 || energy > 100.0) return -1;
    pthread_mutex_lock(&fridge_lock);
    int seed_rc = fridge_seed_if_empty_locked();
    sqlite3_stmt *st = NULL;
    int rc = seed_rc == 0 ? sqlite3_prepare_v2(fridge_db,
        "SELECT quantity FROM r2_fridge_items WHERE name=? COLLATE NOCASE",
        -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) {
        rc = bind_text(st, 1, name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
        if (rc == SQLITE_ROW) {
            sqlite3_int64 existing_quantity = sqlite3_column_int64(st, 0);
            rc = existing_quantity > 0 &&
                 existing_quantity <= (sqlite3_int64)INT_MAX - quantity
                ? SQLITE_OK : SQLITE_TOOBIG;
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_OK;
        }
    }
    if (st) sqlite3_finalize(st);
    st = NULL;
    if (rc == SQLITE_OK) {
        rc = fridge_insert_item_compat(name, description ? description : "", quantity,
                                       fullness, energy, ingredients, taste, 0);
    }
    if (rc == SQLITE_DONE) {
        sqlite3_stmt *q = NULL;
        if (sqlite3_prepare_v2(fridge_db, "SELECT quantity FROM r2_fridge_items WHERE name=? COLLATE NOCASE", -1, &q, NULL) == SQLITE_OK) {
            bind_text(q, 1, name);
            if (sqlite3_step(q) == SQLITE_ROW)
                fridge_mirror_write_warn(name, description, sqlite3_column_int(q, 0),
                                         fullness, energy, "stock addition");
        }
        if (q) sqlite3_finalize(q);
    }
    pthread_mutex_unlock(&fridge_lock);
    return rc == SQLITE_DONE ? 0 : -1;
}

int r2_fridge_add_item(const char *name, const char *description, int quantity,
                      double fullness, double energy, const char *ingredients, const char *taste)
{
    pthread_mutex_lock(&purchase_lock);
    int rc = inventory_prepare_mutation();
    if (rc == 0) rc = fridge_add_item_internal(name, description, quantity, fullness, energy, ingredients, taste);
    pthread_mutex_unlock(&purchase_lock);
    return rc;
}

typedef struct {
    char operation[32];
    char name[REALITY_MAX_TEXT + 1];
    int reality_exists;
    char *reality_description;
    int reality_quantity;
    char *reality_container;
    char *reality_owner;
    sqlite3_int64 item_memory_max_id;
    int fridge_exists;
    char *fridge_description;
    int fridge_quantity;
    double fridge_fullness;
    double fridge_energy;
    char *fridge_ingredients;
    char *fridge_taste;
    int self_snapshot_valid;
    double self_hunger, self_satisfaction, self_seconds_since_meal;
    double self_sleepiness, self_energy;
    sqlite3_int64 self_last_tick;
    char *self_updated_at;
    int starvation_fact_exists;
    char *starvation_fact_value;
    char *starvation_fact_evidence;
    sqlite3_int64 food_experience_max_id;
    int atomic_reality;
    char phase[24];
} InventoryTransferSnapshot;

static void inventory_transfer_snapshot_free(InventoryTransferSnapshot *snapshot)
{
    free(snapshot->reality_description);
    free(snapshot->reality_container);
    free(snapshot->reality_owner);
    free(snapshot->fridge_description);
    free(snapshot->fridge_ingredients);
    free(snapshot->fridge_taste);
    free(snapshot->self_updated_at);
    free(snapshot->starvation_fact_value);
    free(snapshot->starvation_fact_evidence);
}

static int inventory_read_text(sqlite3_stmt *st, int column, char **out)
{
    const char *text = (const char *)sqlite3_column_text(st, column);
    if (!text && sqlite3_column_type(st, column) != SQLITE_NULL)
        return SQLITE_NOMEM;
    if (text && strlen(text) != (size_t)sqlite3_column_bytes(st, column))
        return SQLITE_MISMATCH;
    *out = strdup(text ? text : "");
    return *out ? SQLITE_OK : SQLITE_NOMEM;
}

static int inventory_read_key(sqlite3_stmt *st, int column, char *out, size_t capacity)
{
    const char *text = (const char *)sqlite3_column_text(st, column);
    size_t bytes = (size_t)sqlite3_column_bytes(st, column);
    if (!text || bytes == 0 || bytes >= capacity || strlen(text) != bytes)
        return SQLITE_MISMATCH;
    memcpy(out, text, bytes + 1);
    return SQLITE_OK;
}

static int inventory_read_quantity(sqlite3_stmt *st, int column, int *out)
{
    sqlite3_int64 quantity = sqlite3_column_int64(st, column);
    if (sqlite3_column_type(st, column) != SQLITE_INTEGER || quantity < 0 || quantity > INT_MAX)
        return SQLITE_MISMATCH;
    *out = (int)quantity;
    return SQLITE_OK;
}

/* Caller holds reality_lock. The snapshot is persisted before either database
   is changed, so startup can restore both sides after an interrupted transfer. */
static int inventory_transfer_snapshot_locked(const char *name,
                                               InventoryTransferSnapshot *snapshot)
{
    if (!reality_db || !fridge_db || !name || !*name || !snapshot ||
        strlen(name) >= sizeof(snapshot->name)) return -1;
    memset(snapshot, 0, sizeof(*snapshot));
    snprintf(snapshot->name, sizeof(snapshot->name), "%s", name);
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT description,quantity,container,owner FROM r2_reality_objects "
        "WHERE name=? COLLATE NOCASE", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = bind_text(st, 1, name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
        if (rc == SQLITE_ROW) {
            snapshot->reality_exists = 1;
            rc = inventory_read_text(st, 0, &snapshot->reality_description);
            if (rc == SQLITE_OK) rc = inventory_read_quantity(st, 1, &snapshot->reality_quantity);
            if (rc == SQLITE_OK) rc = inventory_read_text(st, 2, &snapshot->reality_container);
            if (rc == SQLITE_OK) rc = inventory_read_text(st, 3, &snapshot->reality_owner);
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_OK;
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_OK) return -1;

    st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "SELECT COALESCE(MAX(id),0) FROM r2_reality_item_memory", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            snapshot->item_memory_max_id = sqlite3_column_int64(st, 0);
            rc = SQLITE_OK;
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_OK) return -1;

    st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "SELECT hunger,satisfaction,seconds_since_meal,sleepiness,energy,last_tick,updated_at "
        "FROM r2_reality_self WHERE id=1", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            snapshot->self_hunger = sqlite3_column_double(st, 0);
            snapshot->self_satisfaction = sqlite3_column_double(st, 1);
            snapshot->self_seconds_since_meal = sqlite3_column_double(st, 2);
            snapshot->self_sleepiness = sqlite3_column_double(st, 3);
            snapshot->self_energy = sqlite3_column_double(st, 4);
            snapshot->self_last_tick = sqlite3_column_int64(st, 5);
            snapshot->self_snapshot_valid = 1;
            rc = inventory_read_text(st, 6, &snapshot->self_updated_at);
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_OK) return -1;

    st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "SELECT value,evidence FROM r2_reality_self_facts "
        "WHERE key='starvation_72h_logged'", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            snapshot->starvation_fact_exists = 1;
            rc = inventory_read_text(st, 0, &snapshot->starvation_fact_value);
            if (rc == SQLITE_OK) rc = inventory_read_text(st, 1, &snapshot->starvation_fact_evidence);
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_OK;
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_OK) return -1;

    st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "SELECT COALESCE(MAX(id),0) FROM r2_food_experiences", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            snapshot->food_experience_max_id = sqlite3_column_int64(st, 0);
            rc = SQLITE_OK;
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_OK) return -1;

    pthread_mutex_lock(&fridge_lock);
    st = NULL;
    rc = sqlite3_prepare_v2(fridge_db,
        "SELECT description,quantity,fullness,energy,ingredients,taste "
        "FROM r2_fridge_items WHERE name=? COLLATE NOCASE", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = bind_text(st, 1, name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
        if (rc == SQLITE_ROW) {
            snapshot->fridge_exists = 1;
            snapshot->fridge_fullness = sqlite3_column_double(st, 2);
            snapshot->fridge_energy = sqlite3_column_double(st, 3);
            rc = inventory_read_text(st, 0, &snapshot->fridge_description);
            if (rc == SQLITE_OK) rc = inventory_read_quantity(st, 1, &snapshot->fridge_quantity);
            if (rc == SQLITE_OK) rc = inventory_read_text(st, 4, &snapshot->fridge_ingredients);
            if (rc == SQLITE_OK) rc = inventory_read_text(st, 5, &snapshot->fridge_taste);
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_OK;
        }
    }
    if (st) sqlite3_finalize(st);
    pthread_mutex_unlock(&fridge_lock);
    return rc == SQLITE_OK ? 0 : -1;
}

/* Caller holds reality_lock. */
static int inventory_transfer_journal_begin_locked(const char *operation,
                                                    const InventoryTransferSnapshot *snapshot)
{
    if (!reality_db || !operation || !snapshot) return -1;
    if (sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK)
        return -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_inventory_transfer_journal("
        "id,operation,item_name,reality_exists,reality_description,reality_quantity,"
        "reality_container,reality_owner,item_memory_max_id,fridge_exists,fridge_description,"
        "fridge_quantity,fridge_fullness,fridge_energy,fridge_ingredients,fridge_taste,"
        "self_snapshot_valid,self_hunger,self_satisfaction,self_seconds_since_meal,"
        "self_sleepiness,self_energy,self_last_tick,self_updated_at,starvation_fact_exists,"
        "starvation_fact_value,starvation_fact_evidence,food_experience_max_id,phase,atomic_reality) "
        "VALUES(1,?1,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,'pending',"
        "?1 IN ('move_to_fridge','take_from_fridge'))", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        int i = 1;
        rc = sqlite3_bind_text(st, i++, operation, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->name) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, i++, snapshot->reality_exists);
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->reality_description) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, i++, snapshot->reality_quantity);
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->reality_container) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->reality_owner) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, i++, snapshot->item_memory_max_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, i++, snapshot->fridge_exists);
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->fridge_description) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, i++, snapshot->fridge_quantity);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, snapshot->fridge_fullness);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, snapshot->fridge_energy);
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->fridge_ingredients) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->fridge_taste) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, i++, snapshot->self_snapshot_valid);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, snapshot->self_hunger);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, snapshot->self_satisfaction);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, snapshot->self_seconds_since_meal);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, snapshot->self_sleepiness);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, i++, snapshot->self_energy);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, i++, snapshot->self_last_tick);
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->self_updated_at) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, i++, snapshot->starvation_fact_exists);
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->starvation_fact_value) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = bind_text(st, i++, snapshot->starvation_fact_evidence) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, i++, snapshot->food_experience_max_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
    }
    if (st) sqlite3_finalize(st);
    if (rc == SQLITE_DONE)
        rc = sqlite3_changes(reality_db) == 1
            ? sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL) : SQLITE_CONSTRAINT;
    if (rc != SQLITE_OK) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    return 0;
}

/* The caller owns the Reality transaction that changes the stack. */
static int inventory_transfer_commit_owned(const char *operation, const char *name)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "UPDATE r2_inventory_transfer_journal SET phase='committed' "
        "WHERE id=1 AND phase='pending' AND atomic_reality=1 "
        "AND operation=? AND item_name=? COLLATE NOCASE", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, operation) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 2, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1) rc = SQLITE_CONSTRAINT;
    if (sqlite3_finalize(st) != SQLITE_OK && rc == SQLITE_DONE) rc = SQLITE_ERROR;
    if (rc != SQLITE_DONE) return rc;
    st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "SELECT 1 FROM r2_inventory_transfer_journal WHERE id=1 AND phase='committed' "
        "AND atomic_reality=1 AND operation=? AND item_name=? COLLATE NOCASE", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, operation) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 2, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st) == SQLITE_ROW ? sqlite3_step(st) : SQLITE_CONSTRAINT;
    if (sqlite3_finalize(st) != SQLITE_OK && rc == SQLITE_DONE) rc = SQLITE_ERROR;
    return rc;
}

static int inventory_transfer_journal_clear_locked(void)
{
    int rc = sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) return -1;
    rc = sqlite3_exec(reality_db, "DELETE FROM r2_inventory_transfer_journal WHERE id=1",
                      NULL, NULL, NULL);
    if (rc == SQLITE_OK && sqlite3_changes(reality_db) == 1)
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    else if (rc == SQLITE_OK)
        rc = SQLITE_CONSTRAINT;
    if (rc != SQLITE_OK) (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    return rc == SQLITE_OK ? 0 : -1;
}

static int inventory_transfer_journal_clear(void)
{
    pthread_mutex_lock(&reality_lock);
    int rc = inventory_transfer_journal_clear_locked();
    pthread_mutex_unlock(&reality_lock);
    return rc;
}

/* Caller holds reality_lock. Reapplying a restore is safe if a second crash
   happens while recovery is running: the journal is cleared only after both
   authoritative databases have been restored. */
static int inventory_transfer_restore_fridge_locked(const InventoryTransferSnapshot *snapshot)
{
    if (!fridge_db || !snapshot) return -1;
    pthread_mutex_lock(&fridge_lock);
    int rc = sqlite3_exec(fridge_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    sqlite3_stmt *st = NULL;
    if (rc == SQLITE_OK && snapshot->fridge_exists) {
        rc = fridge_insert_item_compat(snapshot->name, snapshot->fridge_description,
            snapshot->fridge_quantity, snapshot->fridge_fullness, snapshot->fridge_energy,
            snapshot->fridge_ingredients, snapshot->fridge_taste, 1);
    } else if (rc == SQLITE_OK) {
        rc = sqlite3_prepare_v2(fridge_db,
            "DELETE FROM r2_fridge_items WHERE name=? COLLATE NOCASE", -1, &st, NULL);
        if (rc == SQLITE_OK)
            rc = bind_text(st, 1, snapshot->name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
        sqlite3_finalize(st);
        st = NULL;
        if (rc == SQLITE_DONE && sqlite3_changes(fridge_db) == 0) {
            rc = sqlite3_prepare_v2(fridge_db,
                "SELECT 1 FROM r2_fridge_items WHERE name=? COLLATE NOCASE", -1, &st, NULL);
            if (rc == SQLITE_OK)
                rc = bind_text(st, 1, snapshot->name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
            sqlite3_finalize(st);
            if (rc == SQLITE_ROW) rc = SQLITE_CONSTRAINT;
        }
    }
    if (rc == SQLITE_DONE) rc = sqlite3_exec(fridge_db, "COMMIT", NULL, NULL, NULL);
    else (void)sqlite3_exec(fridge_db, "ROLLBACK", NULL, NULL, NULL);
    if (rc != SQLITE_OK) (void)sqlite3_exec(fridge_db, "ROLLBACK", NULL, NULL, NULL);
    if (rc == SQLITE_OK) {
        if (snapshot->fridge_exists)
            fridge_mirror_write_warn(snapshot->name, snapshot->fridge_description,
                snapshot->fridge_quantity, snapshot->fridge_fullness,
                snapshot->fridge_energy, "interrupted-transfer recovery");
        else
            fridge_mirror_remove(snapshot->name);
    }
    pthread_mutex_unlock(&fridge_lock);
    return rc == SQLITE_OK ? 0 : -1;
}

/* Caller holds reality_lock. */
static int inventory_transfer_restore_reality_locked(const InventoryTransferSnapshot *snapshot)
{
    if (!reality_db || !snapshot) return -1;
    int rc = sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    sqlite3_stmt *st = NULL;
    if (rc == SQLITE_OK && snapshot->reality_exists) {
        rc = sqlite3_prepare_v2(reality_db,
            "INSERT INTO r2_reality_objects(name,description,quantity,container,owner) "
            "VALUES(?,?,?,?,?) ON CONFLICT(name) DO UPDATE SET description=excluded.description,"
            "quantity=excluded.quantity,container=excluded.container,owner=excluded.owner,"
            "updated_at=CURRENT_TIMESTAMP", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = bind_text(st, 1, snapshot->name) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = bind_text(st, 2, snapshot->reality_description) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, snapshot->reality_quantity);
        if (rc == SQLITE_OK) rc = bind_text(st, 4, snapshot->reality_container) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = bind_text(st, 5, snapshot->reality_owner) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
            rc = SQLITE_CONSTRAINT;
        if (st) sqlite3_finalize(st);
        st = NULL;
    } else if (rc == SQLITE_OK) {
        rc = sqlite3_prepare_v2(reality_db,
            "DELETE FROM r2_reality_objects WHERE name=? COLLATE NOCASE", -1, &st, NULL);
        if (rc == SQLITE_OK)
            rc = bind_text(st, 1, snapshot->name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
        if (st) sqlite3_finalize(st);
        st = NULL;
    }
    if (rc == SQLITE_DONE) {
        rc = sqlite3_prepare_v2(reality_db,
            "DELETE FROM r2_reality_item_memory WHERE id>? AND item_name=? COLLATE NOCASE",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, snapshot->item_memory_max_id);
        if (rc == SQLITE_OK) rc = bind_text(st, 2, snapshot->name) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (st) sqlite3_finalize(st);
        st = NULL;
    }
    if (rc == SQLITE_DONE && snapshot->self_snapshot_valid && !strcmp(snapshot->operation, "eat_from_fridge")) {
        rc = sqlite3_prepare_v2(reality_db,
            "INSERT INTO r2_reality_self(id,hunger,satisfaction,seconds_since_meal,sleepiness,energy,last_tick,updated_at) "
            "VALUES(1,?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET hunger=excluded.hunger,"
            "satisfaction=excluded.satisfaction,seconds_since_meal=excluded.seconds_since_meal,"
            "sleepiness=excluded.sleepiness,energy=excluded.energy,last_tick=excluded.last_tick,"
            "updated_at=excluded.updated_at", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 1, snapshot->self_hunger);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 2, snapshot->self_satisfaction);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 3, snapshot->self_seconds_since_meal);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 4, snapshot->self_sleepiness);
        if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 5, snapshot->self_energy);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 6, snapshot->self_last_tick);
        if (rc == SQLITE_OK) rc = bind_text(st, 7, snapshot->self_updated_at) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
            rc = SQLITE_CONSTRAINT;
        if (st) sqlite3_finalize(st);
        st = NULL;
    }
    if (rc == SQLITE_DONE && snapshot->self_snapshot_valid && !strcmp(snapshot->operation, "eat_from_fridge")) {
        if (snapshot->starvation_fact_exists) {
            rc = sqlite3_prepare_v2(reality_db,
                "INSERT INTO r2_reality_self_facts(key,value,evidence) "
                "VALUES('starvation_72h_logged',?,?) ON CONFLICT(key) DO UPDATE SET "
                "value=excluded.value,evidence=excluded.evidence,updated_at=CURRENT_TIMESTAMP",
                -1, &st, NULL);
            if (rc == SQLITE_OK) rc = bind_text(st, 1, snapshot->starvation_fact_value) == 0 ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = bind_text(st, 2, snapshot->starvation_fact_evidence) == 0 ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
                rc = SQLITE_CONSTRAINT;
        } else {
            rc = sqlite3_prepare_v2(reality_db,
                "DELETE FROM r2_reality_self_facts WHERE key='starvation_72h_logged'",
                -1, &st, NULL);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
    }
    if (rc == SQLITE_DONE && snapshot->self_snapshot_valid && !strcmp(snapshot->operation, "eat_from_fridge")) {
        rc = sqlite3_prepare_v2(reality_db,
            "DELETE FROM r2_food_experiences WHERE id>? AND food_name=? COLLATE NOCASE",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, snapshot->food_experience_max_id);
        if (rc == SQLITE_OK) rc = bind_text(st, 2, snapshot->name) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (st) sqlite3_finalize(st);
    }
    if (rc == SQLITE_DONE) {
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT EXISTS(SELECT 1 FROM r2_reality_objects WHERE name=?1 AND ?2=0) "
            "OR EXISTS(SELECT 1 FROM r2_reality_item_memory WHERE id>?3 AND item_name=?1) "
            "OR (?4 AND (EXISTS(SELECT 1 FROM r2_food_experiences WHERE id>?5 AND food_name=?1) "
            "OR EXISTS(SELECT 1 FROM r2_reality_self_facts "
            "WHERE key='starvation_72h_logged' AND ?6=0)))", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = bind_text(st, 1, snapshot->name) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, snapshot->reality_exists);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, snapshot->item_memory_max_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 4,
            snapshot->self_snapshot_valid && strcmp(snapshot->operation, "eat_from_fridge") == 0);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, snapshot->food_experience_max_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 6, snapshot->starvation_fact_exists);
        if (rc == SQLITE_OK) {
            int step = sqlite3_step(st);
            rc = step == SQLITE_ROW && sqlite3_column_int(st, 0) == 0
                ? SQLITE_DONE : SQLITE_CONSTRAINT;
        }
        sqlite3_finalize(st);
    }
    if (rc == SQLITE_DONE) rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    else (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    if (rc != SQLITE_OK) (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    if (rc == SQLITE_OK) {
        if (snapshot->reality_exists) {
            if (mirror_write(snapshot->name, snapshot->reality_description,
                             snapshot->reality_quantity, snapshot->reality_container) != 0)
                fprintf(stderr, "[R2 Reality] Could not restore room mirror for '%s' after transfer recovery.\n",
                        snapshot->name);
        } else {
            mirror_remove(snapshot->name, "pockets");
        }
    }
    return rc == SQLITE_OK ? 0 : -1;
}

static int inventory_transfer_recover_locked(void)
{
    if (!reality_db || !sqlite3_get_autocommit(reality_db)) return -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT operation,item_name,reality_exists,reality_description,reality_quantity,"
        "reality_container,reality_owner,item_memory_max_id,fridge_exists,fridge_description,"
        "fridge_quantity,fridge_fullness,fridge_energy,fridge_ingredients,fridge_taste,"
        "self_snapshot_valid,self_hunger,self_satisfaction,self_seconds_since_meal,self_sleepiness,"
        "self_energy,self_last_tick,self_updated_at,starvation_fact_exists,starvation_fact_value,"
        "starvation_fact_evidence,food_experience_max_id,phase,atomic_reality "
        "FROM r2_inventory_transfer_journal WHERE id=1", -1, &st, NULL);
    if (rc != SQLITE_OK) return -1;
    rc = sqlite3_step(st);
    if (rc == SQLITE_DONE) {
        sqlite3_finalize(st);
        return 0;
    }
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(st);
        return -1;
    }
    InventoryTransferSnapshot snapshot;
    memset(&snapshot, 0, sizeof(snapshot));
    rc = SQLITE_OK;
    if (rc == SQLITE_OK)
        rc = inventory_read_key(st, 0, snapshot.operation, sizeof(snapshot.operation));
    if (rc == SQLITE_OK)
        rc = inventory_read_key(st, 1, snapshot.name, sizeof(snapshot.name));
    snapshot.reality_exists = sqlite3_column_int(st, 2);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 3, &snapshot.reality_description);
    if (rc == SQLITE_OK) rc = inventory_read_quantity(st, 4, &snapshot.reality_quantity);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 5, &snapshot.reality_container);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 6, &snapshot.reality_owner);
    snapshot.item_memory_max_id = sqlite3_column_int64(st, 7);
    snapshot.fridge_exists = sqlite3_column_int(st, 8);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 9, &snapshot.fridge_description);
    if (rc == SQLITE_OK) rc = inventory_read_quantity(st, 10, &snapshot.fridge_quantity);
    snapshot.fridge_fullness = sqlite3_column_double(st, 11);
    snapshot.fridge_energy = sqlite3_column_double(st, 12);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 13, &snapshot.fridge_ingredients);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 14, &snapshot.fridge_taste);
    snapshot.self_snapshot_valid = sqlite3_column_int(st, 15);
    snapshot.self_hunger = sqlite3_column_double(st, 16);
    snapshot.self_satisfaction = sqlite3_column_double(st, 17);
    snapshot.self_seconds_since_meal = sqlite3_column_double(st, 18);
    snapshot.self_sleepiness = sqlite3_column_double(st, 19);
    snapshot.self_energy = sqlite3_column_double(st, 20);
    snapshot.self_last_tick = sqlite3_column_int64(st, 21);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 22, &snapshot.self_updated_at);
    snapshot.starvation_fact_exists = sqlite3_column_int(st, 23);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 24, &snapshot.starvation_fact_value);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 25, &snapshot.starvation_fact_evidence);
    snapshot.food_experience_max_id = sqlite3_column_int64(st, 26);
    if (rc == SQLITE_OK)
        rc = inventory_read_key(st, 27, snapshot.phase, sizeof(snapshot.phase));
    sqlite3_int64 atomic_reality = sqlite3_column_int64(st, 28);
    if (rc == SQLITE_OK && (sqlite3_column_type(st, 28) != SQLITE_INTEGER ||
        (atomic_reality != 0 && atomic_reality != 1) ||
        (atomic_reality && strcmp(snapshot.operation, "move_to_fridge") &&
                           strcmp(snapshot.operation, "take_from_fridge"))))
        rc = SQLITE_MISMATCH;
    snapshot.atomic_reality = atomic_reality == 1;
    if (sqlite3_finalize(st) != SQLITE_OK && rc == SQLITE_OK) rc = SQLITE_ERROR;

    if (rc == SQLITE_OK && !strcmp(snapshot.phase, "committed")) {
        inventory_transfer_snapshot_free(&snapshot);
        return inventory_transfer_journal_clear_locked();
    }
    if (rc != SQLITE_OK || strcmp(snapshot.phase, "pending") != 0 ||
        inventory_transfer_restore_fridge_locked(&snapshot) != 0 ||
        (!snapshot.atomic_reality && inventory_transfer_restore_reality_locked(&snapshot) != 0)) {
        inventory_transfer_snapshot_free(&snapshot);
        return -1;
    }
    inventory_transfer_snapshot_free(&snapshot);
    if (inventory_transfer_journal_clear_locked() != 0) return -1;
    /* Recovery already holds reality_lock; do not re-enter the ordinary
       bridge's mirror lock. This diagnostic does not claim a committed action. */
    char *recovery_details = NULL;
    if (asprintf(&recovery_details,
            "Object=%s; operation=%s; recovery=rollback to the persisted pre-transfer "
            "snapshot; both Reality and fridge databases were restored.",
            snapshot.name, snapshot.operation) >= 0) {
        const char *summary = "R2 restored the prior state of an interrupted inventory transfer.";
        if (sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
            int staged = factual_stage_owned("inventory_transfer_recovered", summary,
                                             recovery_details, 1, 0) == 0;
            if (factual_finish_owned(staged) != 0)
                fprintf(stderr, "[R2 Reality] Rollback diagnostic publication could not be staged.\n");
        }
        free(recovery_details);
    }
    fprintf(stderr, "[R2 Reality] Rolled back interrupted %s transfer for '%s' to its pre-transfer state.\n",
            snapshot.operation, snapshot.name);
    return 0;
}

static int inventory_transfer_recover(void)
{
    pthread_mutex_lock(&reality_lock);
    int rc = inventory_transfer_recover_locked();
    pthread_mutex_unlock(&reality_lock);
    return rc;
}


/* The caller holds purchase_lock. Settle prior stock changes before using
 * the current stack to decide whether the retained purchase was delivered. */
static int inventory_prepare_mutation(void)
{
    pthread_mutex_lock(&reality_lock);
    int rc = reality_ready && reality_db ? inventory_transfer_recover_locked() : -1;
    if (rc == 0) rc = purchase_journal_recover();
    pthread_mutex_unlock(&reality_lock);
    return rc;
}

int r2_fridge_take(const char *food)
{
    if (!food || !*food || strlen(food) > REALITY_MAX_TEXT ||
        !r2_reality_is_initialized() || !reality_is_home())
        return -1;

    pthread_mutex_lock(&purchase_lock);
    if (!r2_reality_is_initialized() || !reality_is_home() || !fridge_db) {
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }

    InventoryTransferSnapshot snapshot = {0};
    int rc = inventory_prepare_mutation();
    pthread_mutex_lock(&reality_lock);
    if (rc == 0) rc = inventory_transfer_snapshot_locked(food, &snapshot);
    if (rc == 0 && (!snapshot.fridge_exists || snapshot.fridge_quantity < 1))
        rc = -1;
    if (rc == 0)
        rc = inventory_transfer_journal_begin_locked("take_from_fridge", &snapshot);
    pthread_mutex_unlock(&reality_lock);
    if (rc != 0) {
        inventory_transfer_snapshot_free(&snapshot);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }

    int qty = 0;
    double fullness = 0.0, energy = 0.0;
    pthread_mutex_lock(&fridge_lock);
    rc = fridge_seed_if_empty_locked();
    if (rc == 0)
        rc = fridge_change_one(food, NULL, 0, &qty, &fullness, &energy, NULL, 0, NULL, 0);
    if (rc == 0) {
        if (qty == 1) fridge_mirror_remove(food);
        else fridge_mirror_write_warn(food, snapshot.fridge_description, qty - 1, fullness, energy, "stock take");
    }
    pthread_mutex_unlock(&fridge_lock);
    if (rc != 0) {
        if (inventory_transfer_recover() != 0)
            fprintf(stderr, "[R2 Fridge] CRITICAL: could not recover failed take of '%s'; journal retained.\n", food);
        inventory_transfer_snapshot_free(&snapshot);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }

#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_INVENTORY_CRASH_AFTER_FRIDGE_TAKE")) {
        /* Leave the pending journal exactly as a process crash would. */
        inventory_transfer_snapshot_free(&snapshot);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#endif

    rc = reality_add_item_internal(food, snapshot.fridge_description, "pockets", 1, 1);
    inventory_transfer_snapshot_free(&snapshot);
    if (rc != 0) {
        if (inventory_transfer_recover() != 0)
            fprintf(stderr, "[R2 Fridge] CRITICAL: failed-take rollback for '%s' is pending recovery.\n", food);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_INVENTORY_CRASH_AFTER_FRIDGE_TAKE_COMMIT")) {
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#endif
    if (inventory_transfer_journal_clear() != 0)
        fprintf(stderr, "[R2 Fridge] Committed take journal retained for startup cleanup ('%s').\n", food);

    factual_delivery_replay();
    pthread_mutex_unlock(&purchase_lock);
    return 0;
}
int r2_reality_fridge_eat(const char *food, double fullness)
{
    return r2_reality_fridge_eat_with_experience(food, fullness, NULL);
}

int r2_reality_fridge_eat_with_experience(const char *food, double fullness,
                                        int64_t *experience_out)
{
    if (experience_out) *experience_out = 0;
    /* Keep the legacy parameter for ABI compatibility; stock metrics are authoritative. */
    (void)fullness;
    if (!food || !*food || strlen(food) > REALITY_MAX_TEXT ||
        !r2_reality_is_initialized() || !reality_is_home())
        return -1;

    pthread_mutex_lock(&purchase_lock);
    if (!r2_reality_is_initialized() || !reality_is_home() || !fridge_db) {
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
    /* Settle any retained transfer before ticking, and any retained purchase
       before consuming stock that may be evidence of its delivery. */
    if (inventory_prepare_mutation() != 0) {
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }

    /* Advance the clock before taking the rollback snapshot. The inner meal
       transaction skips its usual tick and commits the journal phase together
       with needs and food-experience writes. */
    if (reality_tick_purchase_locked() != 0) {
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }

    InventoryTransferSnapshot snapshot = {0};
    pthread_mutex_lock(&reality_lock);
    int rc = inventory_transfer_recover_locked();
    if (rc == 0) rc = inventory_transfer_snapshot_locked(food, &snapshot);
    if (rc == 0 && (!snapshot.fridge_exists || snapshot.fridge_quantity < 1 ||
                    !isfinite(snapshot.fridge_fullness) || snapshot.fridge_fullness <= 0.0))
        rc = -1;
    if (rc == 0)
        rc = inventory_transfer_journal_begin_locked("eat_from_fridge", &snapshot);
    pthread_mutex_unlock(&reality_lock);
    if (rc != 0) {
        inventory_transfer_snapshot_free(&snapshot);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }

    int qty = 0;
    double stored_fullness = 0.0, energy = 0.0;
    pthread_mutex_lock(&fridge_lock);
    rc = fridge_change_one(food, NULL, 0, &qty, &stored_fullness, &energy, NULL, 0, NULL, 0);
    if (rc == 0) {
        if (qty == 1) fridge_mirror_remove(food);
        else fridge_mirror_write_warn(food, snapshot.fridge_description, qty - 1, stored_fullness, energy,
                                      "meal stock consumption");
    }
    pthread_mutex_unlock(&fridge_lock);
    if (rc != 0 || !isfinite(stored_fullness) || stored_fullness <= 0.0) {
        if (inventory_transfer_recover() != 0)
            fprintf(stderr, "[R2 Fridge] CRITICAL: failed meal rollback for '%s' is pending recovery.\n", food);
        inventory_transfer_snapshot_free(&snapshot);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }

#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_INVENTORY_CRASH_AFTER_FRIDGE_EAT_STOCK")) {
        /* Leave the pending journal as if the process died before the meal transaction. */
        inventory_transfer_snapshot_free(&snapshot);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#endif

    int64_t experience_id = 0;
    rc = reality_eat_internal(food, stored_fullness, 0, energy,
                              snapshot.fridge_ingredients, snapshot.fridge_taste, &experience_id);
    inventory_transfer_snapshot_free(&snapshot);
    if (rc != 0) {
        if (inventory_transfer_recover() != 0)
            fprintf(stderr, "[R2 Fridge] CRITICAL: failed meal rollback for '%s' is pending recovery.\n", food);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }

#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_INVENTORY_CRASH_AFTER_FRIDGE_EAT_COMMIT")) {
        /* The meal transaction committed the journal phase atomically. */
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#endif

    if (inventory_transfer_journal_clear() != 0)
        fprintf(stderr, "[R2 Fridge] Committed meal journal retained for startup cleanup ('%s').\n", food);
    factual_delivery_replay();
    food_learning_replay();
    pthread_mutex_unlock(&purchase_lock);
    if (experience_out) *experience_out = experience_id;
    return 0;
}

/* A failed schema read is different from an older schema missing a field. */
static int legacy_schema_has(const char *sql, const char *name, const char *column)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, name, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK && column)
        rc = sqlite3_bind_text(st, 2, column, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc == SQLITE_ROW) return 1;
    return rc == SQLITE_DONE ? 0 : -1;
}

static int legacy_table_exists(const char *name)
{
    return legacy_schema_has(
        "SELECT 1 FROM legacy.sqlite_master WHERE type='table' AND name=?", name, NULL);
}

static int legacy_column_exists(const char *table, const char *column)
{
    return legacy_schema_has(
        "SELECT 1 FROM pragma_table_info(?,'legacy') WHERE name=? COLLATE NOCASE",
        table, column);
}

static const char *legacy_column_expr(const char *table, const char *column,
                                      const char *fallback)
{
    int found = legacy_column_exists(table, column);
    if (found < 0) return NULL;
    return found ? column : fallback;
}

/* Copy a legacy table using explicit destination columns. Missing optional
 * fields receive a neutral/legacy-compatible expression; required identity
 * fields must exist or migration fails rather than silently dropping data.
 * History tables omit auto IDs so old rows can coexist with new DB rows. */
static int legacy_copy_table(const char *table,
                             const char *const *columns,
                             const char *const *fallbacks, size_t column_count,
                             const char *const *required, size_t required_count)
{
    int exists = legacy_table_exists(table);
    if (exists <= 0) return exists;
    for (size_t i = 0; i < required_count; ++i) {
        if (legacy_column_exists(table, required[i]) != 1) {
            fprintf(stderr,
                    "[R2 Reality] Legacy table %s is missing required column %s; refusing incomplete migration.\n",
                    table, required[i]);
            return -1;
        }
    }

    char sql[8192];
    size_t used = 0;
#define LEGACY_APPEND_SQL(...) do { \
        int written = snprintf(sql + used, sizeof(sql) - used, __VA_ARGS__); \
        if (written < 0 || (size_t)written >= sizeof(sql) - used) { \
            fprintf(stderr, "[R2 Reality] Legacy migration SQL exceeded its bound for %s.\n", table); \
            return -1; \
        } \
        used += (size_t)written; \
    } while (0)
    LEGACY_APPEND_SQL("INSERT INTO main.%s (", table);
    for (size_t i = 0; i < column_count; ++i)
        LEGACY_APPEND_SQL("%s%s", i ? "," : "", columns[i]);
    LEGACY_APPEND_SQL(") SELECT ");
    for (size_t i = 0; i < column_count; ++i) {
        const char *expr = legacy_column_expr(table, columns[i], fallbacks[i]);
        if (!expr) {
            fprintf(stderr,
                    "[R2 Reality] No safe fallback for legacy column %s.%s.\n",
                    table, columns[i]);
            return -1;
        }
        LEGACY_APPEND_SQL("%s%s", i ? "," : "", expr);
    }
    LEGACY_APPEND_SQL(" FROM legacy.%s WHERE 1 ON CONFLICT DO NOTHING", table);
#undef LEGACY_APPEND_SQL
    return exec_sql(sql);
}

/* Merge learned preference aggregates instead of overwriting ratings already
 * recorded in the destination database. The migration transaction makes this
 * safe to retry after any interrupted startup. */
static int legacy_merge_preference_table(const char *table, const char *key_column)
{
    int exists = legacy_table_exists(table);
    if (exists <= 0) return exists;
    if (legacy_column_exists(table, key_column) != 1) {
        fprintf(stderr, "[R2 Reality] Legacy preference table %s lacks %s.\n",
                table, key_column);
        return -1;
    }
    const char *sum = legacy_column_expr(table, "satisfaction_sum", "0");
    const char *count = legacy_column_expr(table, "rating_count", "0");
    const char *updated = legacy_column_expr(table, "updated_at", "0");
    if (!sum || !count || !updated) return -1;
    char sql[4096];
    int n = snprintf(sql, sizeof(sql),
        "INSERT INTO main.%s(%s,satisfaction_sum,rating_count,updated_at) "
        "SELECT %s,COALESCE(%s,0),COALESCE(%s,0),COALESCE(%s,0) "
        "FROM legacy.%s WHERE 1 "
        "ON CONFLICT(%s) DO UPDATE SET "
        "satisfaction_sum=satisfaction_sum+excluded.satisfaction_sum,"
        "rating_count=rating_count+excluded.rating_count,"
        "updated_at=MAX(updated_at,excluded.updated_at)",
        table, key_column, key_column, sum, count, updated,
        table, key_column);
    if (n <= 0 || (size_t)n >= sizeof(sql)) return -1;
    return exec_sql(sql);
}

/* One-time, transactional migration from older releases where Reality-owned
 * tables lived inside r2_memory.db. The source database is read only here and
 * is never cleared or rewritten; Life Log and searchable memory stay there. */
static int migrate_legacy_reality(void)
{
    if (access(R2_DIARY_DATABASE, F_OK) != 0) return errno == ENOENT ? 0 : -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT value FROM r2_reality_meta WHERE key='legacy_reality_migrated'",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc == SQLITE_ROW) return 0;
    if (rc != SQLITE_DONE) return -1;
    st = NULL;
    if (sqlite3_prepare_v2(reality_db, "ATTACH DATABASE ? AS legacy", -1, &st, NULL) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return -1;
    }
    bind_text(st, 1, R2_DIARY_DATABASE);
    rc = sqlite3_step(st);
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        (void)sqlite3_exec(reality_db, "DETACH DATABASE legacy", NULL, NULL, NULL);
        return -1;
    }

    int result = exec_sql("BEGIN IMMEDIATE");
    const char *container_cols[] = {"name","kind","description","parent"};
    const char *container_defaults[] = {NULL,"'container'","NULL","NULL"};
    const char *container_required[] = {"name"};
    const char *fact_cols[] = {"key","value","evidence","updated_at"};
    const char *fact_defaults[] = {NULL,NULL,"NULL","CURRENT_TIMESTAMP"};
    const char *fact_required[] = {"key","value"};
    const char *tick_cols[] = {"previous_tick","current_tick","elapsed_seconds","created_at"};
    const char *tick_defaults[] = {NULL,NULL,"current_tick-previous_tick","CURRENT_TIMESTAMP"};
    const char *tick_required[] = {"previous_tick","current_tick"};
    const char *object_cols[] = {"name","description","quantity","container","owner","created_at","updated_at"};
    const char *object_container_default =
        legacy_column_expr("r2_reality_objects", "location", "'room'");
    const char *object_defaults[] = {NULL,"NULL","1",object_container_default,"'R2'","CURRENT_TIMESTAMP","CURRENT_TIMESTAMP"};
    const char *object_required[] = {"name"};
    int legacy_created_at = legacy_column_exists("r2_reality_item_memory", "created_at");
    const char *legacy_collected_at_default = legacy_created_at == 1
            ? "CAST(strftime('%s',created_at) AS INTEGER)"
            : "CAST(strftime('%s','now') AS INTEGER)";
    const char *legacy_decay_at_default =
        legacy_column_expr("r2_reality_item_memory", "collected_at", legacy_collected_at_default);
    if (!object_container_default || legacy_created_at < 0 || !legacy_decay_at_default)
        result = -1;
    const char *item_memory_cols[] = {"item_name","description","exact_quantity","approximate_quantity","precision","collected_at","last_decay_at"};
    const char *item_memory_defaults[] = {NULL,"NULL","NULL","NULL","'exact'",legacy_collected_at_default,legacy_decay_at_default};
    const char *item_memory_required[] = {"item_name"};
    const char *food_experience_cols[] = {"food_name","ingredients","fullness","energy_bonus","satisfaction","notes","eaten_at","rated_at","taste"};
    const char *food_experience_defaults[] = {NULL,"NULL",NULL,"0.0","NULL","NULL",NULL,"NULL","NULL"};
    const char *food_experience_required[] = {"food_name","fullness","eaten_at"};
    const char *food_meta_cols[] = {"key","value"};
    const char *food_meta_defaults[] = {NULL,NULL};
    const char *food_meta_required[] = {"key","value"};
    const char *money_cols[] = {"id","cash_cents","bank_cents","updated_at"};
    const char *money_defaults[] = {"1",NULL,NULL,"CURRENT_TIMESTAMP"};
    const char *money_required[] = {"cash_cents","bank_cents"};
    const char *tv_state_cols[] = {"id","power","source_kind","source_value","updated_at"};
    const char *tv_state_defaults[] = {"1",NULL,NULL,NULL,"CURRENT_TIMESTAMP"};
    const char *tv_state_required[] = {"power","source_kind","source_value"};
    const char *tv_device_cols[] = {"name","connection_kind","port","connected","updated_at"};
    const char *tv_device_defaults[] = {NULL,NULL,NULL,"1","CURRENT_TIMESTAMP"};
    const char *tv_device_required[] = {"name","connection_kind","port"};
    const char *tape_cols[] = {"media_path","position_seconds","updated_at"};
    const char *tape_defaults[] = {NULL,"0","CURRENT_TIMESTAMP"};
    const char *tape_required[] = {"media_path"};
    const char *vcr_state_cols[] = {"id","cassette_path","transport","updated_at"};
    const char *vcr_state_defaults[] = {"1","NULL",NULL,"CURRENT_TIMESTAMP"};
    const char *vcr_state_required[] = {"transport"};

    if (result == 0)
        result = legacy_copy_table("r2_reality_meta", food_meta_cols, food_meta_defaults,
                                   sizeof(food_meta_cols)/sizeof(food_meta_cols[0]),
                                   food_meta_required, sizeof(food_meta_required)/sizeof(food_meta_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_reality_containers", container_cols, container_defaults,
                                   sizeof(container_cols)/sizeof(container_cols[0]),
                                   container_required, sizeof(container_required)/sizeof(container_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_reality_self_facts", fact_cols, fact_defaults,
                                   sizeof(fact_cols)/sizeof(fact_cols[0]),
                                   fact_required, sizeof(fact_required)/sizeof(fact_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_reality_ticks", tick_cols, tick_defaults,
                                   sizeof(tick_cols)/sizeof(tick_cols[0]),
                                   tick_required, sizeof(tick_required)/sizeof(tick_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_reality_item_memory", item_memory_cols, item_memory_defaults,
                                   sizeof(item_memory_cols)/sizeof(item_memory_cols[0]),
                                   item_memory_required, sizeof(item_memory_required)/sizeof(item_memory_required[0]));

    int has_objects = legacy_table_exists("r2_reality_objects");
    const char *object_container =
        legacy_column_expr("r2_reality_objects", "container", object_container_default);
    if (has_objects < 0 || !object_container) result = -1;
    if (result == 0 && has_objects) {
        char sql[1024];
        int n = snprintf(sql, sizeof(sql),
            "INSERT INTO main.r2_reality_containers(name,kind,description,parent) "
            "SELECT DISTINCT %s,'container','Recovered legacy object container','room' "
            "FROM legacy.r2_reality_objects WHERE %s IS NOT NULL AND %s<>'' "
            "ON CONFLICT(name) DO NOTHING",
            object_container, object_container, object_container);
        result = n > 0 && (size_t)n < sizeof(sql) ? exec_sql(sql) : -1;
    }
    if (result == 0)
        result = legacy_copy_table("r2_reality_objects", object_cols, object_defaults,
                                   sizeof(object_cols)/sizeof(object_cols[0]),
                                   object_required, sizeof(object_required)/sizeof(object_required[0]));

    const char *self_cols[] = {"id","hunger","satisfaction","seconds_since_meal","sleepiness","energy","last_tick","updated_at"};
    const char *self_defaults[] = {NULL,NULL,"100","0","0","100","0","CURRENT_TIMESTAMP"};
    const char *self_required[] = {"id","hunger"};
    if (result == 0)
        result = legacy_copy_table("r2_reality_self", self_cols, self_defaults,
                                   sizeof(self_cols)/sizeof(self_cols[0]),
                                   self_required, sizeof(self_required)/sizeof(self_required[0]));

    if (result == 0)
        result = legacy_copy_table("r2_food_experiences", food_experience_cols, food_experience_defaults,
                                   sizeof(food_experience_cols)/sizeof(food_experience_cols[0]),
                                   food_experience_required, sizeof(food_experience_required)/sizeof(food_experience_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_food_experience_meta", food_meta_cols, food_meta_defaults,
                                   sizeof(food_meta_cols)/sizeof(food_meta_cols[0]),
                                   food_meta_required, sizeof(food_meta_required)/sizeof(food_meta_required[0]));
    if (result == 0)
        result = legacy_merge_preference_table("r2_food_preferences", "food_name");
    if (result == 0)
        result = legacy_merge_preference_table("r2_food_ingredient_preferences", "ingredient");

    if (result == 0)
        result = legacy_copy_table("r2_money_account", money_cols, money_defaults,
                                   sizeof(money_cols)/sizeof(money_cols[0]),
                                   money_required, sizeof(money_required)/sizeof(money_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_tv_devices", tv_device_cols, tv_device_defaults,
                                   sizeof(tv_device_cols)/sizeof(tv_device_cols[0]),
                                   tv_device_required, sizeof(tv_device_required)/sizeof(tv_device_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_tv_vcr_tapes", tape_cols, tape_defaults,
                                   sizeof(tape_cols)/sizeof(tape_cols[0]),
                                   tape_required, sizeof(tape_required)/sizeof(tape_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_tv_state", tv_state_cols, tv_state_defaults,
                                   sizeof(tv_state_cols)/sizeof(tv_state_cols[0]),
                                   tv_state_required, sizeof(tv_state_required)/sizeof(tv_state_required[0]));
    if (result == 0)
        result = legacy_copy_table("r2_tv_vcr_state", vcr_state_cols, vcr_state_defaults,
                                   sizeof(vcr_state_cols)/sizeof(vcr_state_cols[0]),
                                   vcr_state_required, sizeof(vcr_state_required)/sizeof(vcr_state_required[0]));

    if (result == 0)
        result = exec_sql(
            "INSERT INTO main.r2_reality_meta(key,value) VALUES('legacy_reality_migrated','yes') "
            "ON CONFLICT(key) DO UPDATE SET value='yes'");

    if (result == 0) {
        if (exec_sql("COMMIT") != 0) result = -1;
    }
    if (result != 0) (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    (void)sqlite3_exec(reality_db, "DETACH DATABASE legacy", NULL, NULL, NULL);
    if (result == 0)
        fprintf(stderr,
                "[R2 Reality] Legacy Reality tables migrated into r2_reality.db; r2_memory.db remains intact.\n");
    return result;
}

static int reality_column_exists(const char *table, const char *column)
{
    char sql[256];
    int n = snprintf(sql, sizeof(sql), "PRAGMA table_info(%s)", table);
    if (n < 0 || (size_t)n >= sizeof(sql)) return 0;
    sqlite3_stmt *st = NULL;
    int found = 0;
    if (sqlite3_prepare_v2(reality_db, sql, -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char *name = sqlite3_column_text(st, 1);
            if (name && !strcasecmp((const char *)name, column)) {
                found = 1;
                break;
            }
        }
    }
    if (st) sqlite3_finalize(st);
    return found;
}

static int reality_table_exists(const char *table)
{
    sqlite3_stmt *st = NULL;
    int exists = 0;
    if (sqlite3_prepare_v2(reality_db,
            "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?",
            -1, &st, NULL) == SQLITE_OK) {
        int rc = sqlite3_bind_text(st, 1, table, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) exists = sqlite3_step(st) == SQLITE_ROW;
    }
    if (st) sqlite3_finalize(st);
    return exists;
}

static int reality_ensure_existing_column(const char *table, const char *column,
                                          const char *definition)
{
    /* Only alter tables that already exist. Fresh tables are created by the
       canonical schema below; this pass must run before its indexes/inserts. */
    if (!reality_table_exists(table) || reality_column_exists(table, column))
        return 0;
    char sql[512];
    int n = snprintf(sql, sizeof(sql),
                     "ALTER TABLE %s ADD COLUMN %s %s;",
                     table, column, definition);
    if (n < 0 || (size_t)n >= sizeof(sql)) return -1;
    if (exec_sql(sql) != 0) {
        fprintf(stderr, "[R2 Reality] Could not migrate %s.%s: %s\n",
                table, column, sqlite3_errmsg(reality_db));
        return -1;
    }
    return 0;
}

static int migrate_existing_reality_schema(void)
{
    static const char *const columns[][3] = {
        {"r2_reality_item_memory","description","TEXT"},
        {"r2_reality_item_memory","exact_quantity","INTEGER"},
        {"r2_reality_item_memory","approximate_quantity","INTEGER"},
        {"r2_reality_item_memory","precision","TEXT NOT NULL DEFAULT 'exact'"},
        {"r2_reality_item_memory","collected_at","INTEGER NOT NULL DEFAULT 0"},
        {"r2_reality_item_memory","last_decay_at","INTEGER NOT NULL DEFAULT 0"},

        {"r2_food_experiences","ingredients","TEXT"},
        {"r2_food_experiences","taste","TEXT"},
        {"r2_food_experiences","fullness","REAL NOT NULL DEFAULT 0"},
        {"r2_food_experiences","energy_bonus","REAL NOT NULL DEFAULT 0"},
        {"r2_food_experiences","satisfaction","INTEGER"},
        {"r2_food_experiences","notes","TEXT"},
        {"r2_food_experiences","eaten_at","INTEGER NOT NULL DEFAULT 0"},
        {"r2_food_experiences","rated_at","INTEGER"},

        {"r2_food_ingredient_preferences","satisfaction_sum","REAL NOT NULL DEFAULT 0"},
        {"r2_food_ingredient_preferences","rating_count","INTEGER NOT NULL DEFAULT 0"},
        {"r2_food_ingredient_preferences","updated_at","INTEGER NOT NULL DEFAULT 0"},
        {"r2_food_preferences","satisfaction_sum","REAL NOT NULL DEFAULT 0"},
        {"r2_food_preferences","rating_count","INTEGER NOT NULL DEFAULT 0"},
        {"r2_food_preferences","updated_at","INTEGER NOT NULL DEFAULT 0"},

        {"r2_reality_self_facts","evidence","TEXT"},
        {"r2_reality_self_facts","updated_at","TEXT NOT NULL DEFAULT ''"},
        {"r2_money_account","cash_cents","INTEGER NOT NULL DEFAULT 0"},
        {"r2_money_account","bank_cents","INTEGER NOT NULL DEFAULT 0"},
        {"r2_money_account","updated_at","TEXT NOT NULL DEFAULT ''"},

        {"r2_tv_state","power","INTEGER NOT NULL DEFAULT 0"},
        {"r2_tv_state","source_kind","TEXT NOT NULL DEFAULT 'input'"},
        {"r2_tv_state","source_value","INTEGER NOT NULL DEFAULT 1"},
        {"r2_tv_state","updated_at","TEXT NOT NULL DEFAULT ''"},
        {"r2_tv_devices","connection_kind","TEXT NOT NULL DEFAULT 'input'"},
        {"r2_tv_devices","port","INTEGER NOT NULL DEFAULT 2"},
        {"r2_tv_devices","connected","INTEGER NOT NULL DEFAULT 1"},
        {"r2_tv_devices","updated_at","TEXT NOT NULL DEFAULT ''"},
        {"r2_tv_vcr_tapes","position_seconds","REAL NOT NULL DEFAULT 0"},
        {"r2_tv_vcr_tapes","updated_at","TEXT NOT NULL DEFAULT ''"},
        {"r2_tv_vcr_state","cassette_path","TEXT"},
        {"r2_tv_vcr_state","transport","TEXT NOT NULL DEFAULT 'stop'"},
        {"r2_tv_vcr_state","updated_at","TEXT NOT NULL DEFAULT ''"},

        {"r2_reality_containers","kind","TEXT NOT NULL DEFAULT 'container'"},
        {"r2_reality_containers","description","TEXT"},
        {"r2_reality_containers","parent","TEXT"},
        {"r2_reality_containers","created_at","TEXT NOT NULL DEFAULT ''"},
        {"r2_reality_objects","description","TEXT"},
        {"r2_reality_objects","quantity","INTEGER NOT NULL DEFAULT 1"},
        {"r2_reality_objects","container","TEXT NOT NULL DEFAULT 'room'"},
        {"r2_reality_objects","owner","TEXT NOT NULL DEFAULT 'R2'"},
        {"r2_reality_objects","created_at","TEXT NOT NULL DEFAULT ''"},
        {"r2_reality_objects","updated_at","TEXT NOT NULL DEFAULT ''"},
        {"r2_reality_ticks","elapsed_seconds","INTEGER NOT NULL DEFAULT 0"},
        {"r2_reality_ticks","created_at","TEXT NOT NULL DEFAULT ''"}
    };
    for (size_t i = 0; i < sizeof(columns) / sizeof(columns[0]); ++i) {
        if (reality_ensure_existing_column(columns[i][0], columns[i][1],
                                           columns[i][2]) != 0)
            return -1;
    }

    /* The current schema permits only one connected device per physical port.
       Older DBs did not always enforce that rule. Keep every device row, but
       mark later collisions disconnected before the new unique index is made. */
    if (reality_table_exists("r2_tv_devices") &&
        exec_sql(
            "UPDATE r2_tv_devices SET connected=0 "
            "WHERE connected=1 AND rowid NOT IN ("
            "SELECT MIN(rowid) FROM r2_tv_devices WHERE connected=1 "
            "GROUP BY connection_kind,port);") != 0)
        return -1;

    return 0;
}

static int backfill_reality_timestamps(void)
{
    /* This runs after CREATE TABLE statements, so fresh and upgraded tables
       both exist. Never overwrite a non-empty timestamp or modeled state. */
    return exec_sql(
        "UPDATE r2_reality_item_memory SET collected_at=CAST(strftime('%s','now') AS INTEGER) WHERE collected_at IS NULL OR collected_at=0;"
        "UPDATE r2_reality_item_memory SET last_decay_at=collected_at WHERE last_decay_at IS NULL OR last_decay_at=0;"
        "UPDATE r2_food_ingredient_preferences SET updated_at=CAST(strftime('%s','now') AS INTEGER) WHERE updated_at IS NULL OR updated_at=0;"
        "UPDATE r2_food_preferences SET updated_at=CAST(strftime('%s','now') AS INTEGER) WHERE updated_at IS NULL OR updated_at=0;"
        "UPDATE r2_reality_self_facts SET updated_at=CURRENT_TIMESTAMP WHERE updated_at IS NULL OR updated_at='';"
        "UPDATE r2_money_account SET updated_at=CURRENT_TIMESTAMP WHERE updated_at IS NULL OR updated_at='';"
        "UPDATE r2_tv_state SET updated_at=CURRENT_TIMESTAMP WHERE updated_at IS NULL OR updated_at='';"
        "UPDATE r2_tv_devices SET updated_at=CURRENT_TIMESTAMP WHERE updated_at IS NULL OR updated_at='';"
        "UPDATE r2_tv_vcr_tapes SET updated_at=CURRENT_TIMESTAMP WHERE updated_at IS NULL OR updated_at='';"
        "UPDATE r2_tv_vcr_state SET updated_at=CURRENT_TIMESTAMP WHERE updated_at IS NULL OR updated_at='';"
        "UPDATE r2_reality_containers SET created_at=CURRENT_TIMESTAMP WHERE created_at IS NULL OR created_at='';"
        "UPDATE r2_reality_objects SET created_at=CURRENT_TIMESTAMP WHERE created_at IS NULL OR created_at='';"
        "UPDATE r2_reality_objects SET updated_at=CURRENT_TIMESTAMP WHERE updated_at IS NULL OR updated_at='';"
        "UPDATE r2_reality_ticks SET created_at=CURRENT_TIMESTAMP WHERE created_at IS NULL OR created_at='';");
}

static int reality_ensure_self_column(const char *column, const char *definition)
{
    if (reality_column_exists("r2_reality_self", column)) return 0;
    char sql[512];
    int n = snprintf(sql, sizeof(sql),
                     "ALTER TABLE r2_reality_self ADD COLUMN %s %s;",
                     column, definition);
    if (n < 0 || (size_t)n >= sizeof(sql)) return -1;
    return exec_sql(sql);
}

static int migrate_reality_self_schema(void)
{
    const char *columns[][2] = {
        {"hunger", "REAL NOT NULL DEFAULT 0"},
        {"satisfaction", "REAL NOT NULL DEFAULT 100"},
        {"seconds_since_meal", "REAL NOT NULL DEFAULT 0"},
        {"sleepiness", "REAL NOT NULL DEFAULT 0"},
        {"energy", "REAL NOT NULL DEFAULT 100"},
        {"last_tick", "INTEGER NOT NULL DEFAULT 0"},
        {"updated_at", "TEXT NOT NULL DEFAULT ''"}
    };
    for (size_t i = 0; i < sizeof(columns) / sizeof(columns[0]); ++i) {
        if (reality_ensure_self_column(columns[i][0], columns[i][1]) != 0)
            return -1;
    }
    return 0;
}

static int migrate_hunger_fullness_semantics(void)
{
    if (exec_sql("BEGIN IMMEDIATE") != 0) return -1;
    int rc = exec_sql(
        "INSERT OR IGNORE INTO r2_reality_meta(key,value) "
        "VALUES('hunger_fullness_semantics_v2','no')");
    sqlite3_stmt *st = NULL;
    int pending = 0;
    if (rc == 0 && sqlite3_prepare_v2(reality_db,
            "SELECT value FROM r2_reality_meta WHERE key='hunger_fullness_semantics_v2'",
            -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
        const char *marker = (const char *)sqlite3_column_text(st, 0);
        pending = marker && strcmp(marker, "no") == 0 && sqlite3_column_bytes(st, 0) == 2;
        if (!pending && (!marker || strcmp(marker, "yes") != 0 ||
                         sqlite3_column_bytes(st, 0) != 3))
            rc = -1;
    } else {
        rc = -1;
    }
    sqlite3_finalize(st);
    if (rc == 0 && pending) {
        if (exec_sql("UPDATE r2_reality_self SET hunger=MIN(100,MAX(0,100-hunger)) WHERE id=1") != 0 ||
            sqlite3_changes(reality_db) != 1 ||
            exec_sql("UPDATE r2_reality_meta SET value='yes' WHERE key='hunger_fullness_semantics_v2' AND value='no'") != 0 ||
            sqlite3_changes(reality_db) != 1)
            rc = -1;
    }
    if (rc == 0) rc = exec_sql("COMMIT");
    if (rc != 0) (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    return rc;
}

int r2_reality_init(void)
{
    pthread_mutex_lock(&reality_lock);
    if (reality_ready) { pthread_mutex_unlock(&reality_lock); return 0; }
    if (make_room_dirs() != 0) { pthread_mutex_unlock(&reality_lock); return -1; }

    char reality_path[1200];
    snprintf(reality_path, sizeof(reality_path), "%s/r2_reality.db", R2_HOME);
    int rc = sqlite3_open_v2(reality_path, &reality_db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Reality] Cannot open dedicated database %s: %s\n",
                reality_path, reality_db ? sqlite3_errmsg(reality_db) : "unknown error");
        if (reality_db) sqlite3_close(reality_db);
        reality_db = NULL;
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    sqlite3_busy_timeout(reality_db, 5000);
    rc = sqlite3_exec(reality_db,
        "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA foreign_keys=ON;",
        NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Reality] Could not configure persistent database durability: %s\n",
                sqlite3_errmsg(reality_db));
        sqlite3_close(reality_db);
        reality_db = NULL;
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    if (migrate_existing_reality_schema() != 0) {
        fprintf(stderr, "[R2 Reality] Could not migrate existing Reality-owned tables before schema setup.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    const char *schema =
        "CREATE TABLE IF NOT EXISTS r2_reality_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS r2_location_delivery (id INTEGER PRIMARY KEY CHECK(id=1),location TEXT NOT NULL,is_home INTEGER NOT NULL CHECK(is_home IN (0,1)));"
        "CREATE TABLE IF NOT EXISTS r2_reality_factual_outbox ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,delivery_key TEXT NOT NULL UNIQUE,"
        "event_type TEXT NOT NULL,summary TEXT NOT NULL,details TEXT,"
        "utc_time TEXT NOT NULL,local_time TEXT NOT NULL,monotonic_ms INTEGER NOT NULL,"
        "session_id INTEGER NOT NULL,remember INTEGER NOT NULL CHECK(remember IN (0,1)),"
        "mirror_done INTEGER NOT NULL DEFAULT 0 CHECK(mirror_done IN (0,1)),"
        "log_done INTEGER NOT NULL CHECK(log_done IN (0,1)),"
        "start_offset INTEGER,device INTEGER,inode INTEGER,"
        "CHECK((start_offset IS NULL AND device IS NULL AND inode IS NULL) OR "
        "(start_offset>=0 AND device IS NOT NULL AND inode IS NOT NULL)));"
        "CREATE INDEX IF NOT EXISTS r2_reality_factual_mirror_idx ON r2_reality_factual_outbox(mirror_done,id);"
        "CREATE INDEX IF NOT EXISTS r2_reality_factual_log_idx ON r2_reality_factual_outbox(log_done,id);"
        "CREATE TABLE IF NOT EXISTS r2_reality_item_memory (id INTEGER PRIMARY KEY AUTOINCREMENT, item_name TEXT NOT NULL COLLATE NOCASE, description TEXT, exact_quantity INTEGER, approximate_quantity INTEGER, precision TEXT NOT NULL DEFAULT 'exact' CHECK(precision IN ('exact','approximate','vague')), collected_at INTEGER NOT NULL, last_decay_at INTEGER NOT NULL);"
        "CREATE INDEX IF NOT EXISTS r2_reality_item_memory_age_idx ON r2_reality_item_memory(collected_at);"
        "CREATE TABLE IF NOT EXISTS r2_food_experiences (id INTEGER PRIMARY KEY AUTOINCREMENT, food_name TEXT NOT NULL COLLATE NOCASE, ingredients TEXT, fullness REAL NOT NULL, energy_bonus REAL NOT NULL, satisfaction INTEGER, notes TEXT, eaten_at INTEGER NOT NULL, rated_at INTEGER, taste TEXT);"
        "CREATE INDEX IF NOT EXISTS r2_food_experiences_food_idx ON r2_food_experiences(food_name,eaten_at);"
        "CREATE TABLE IF NOT EXISTS r2_food_learning_delivery ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,delivery_key TEXT NOT NULL UNIQUE,"
        "experience_id INTEGER NOT NULL REFERENCES r2_food_experiences(id),"
        "food_name TEXT NOT NULL COLLATE NOCASE,is_rating INTEGER NOT NULL CHECK(is_rating IN (0,1)),"
        "score INTEGER NOT NULL CHECK(score BETWEEN -1 AND 100),occurred_at INTEGER NOT NULL CHECK(occurred_at>0),"
        "details TEXT NOT NULL,reward_done INTEGER NOT NULL CHECK(reward_done IN (0,1)),"
        "addiction_done INTEGER NOT NULL DEFAULT 0 CHECK(addiction_done IN (0,1)),"
        "CHECK(is_rating=0 OR (score>=0 AND reward_done=1)),UNIQUE(experience_id,is_rating));"
        "CREATE INDEX IF NOT EXISTS r2_food_learning_reward_idx ON r2_food_learning_delivery(reward_done,id);"
        "CREATE INDEX IF NOT EXISTS r2_food_learning_addiction_idx ON r2_food_learning_delivery(addiction_done,id);"
        "CREATE INDEX IF NOT EXISTS r2_food_learning_target_idx ON r2_food_learning_delivery(food_name,addiction_done,id);"
        "CREATE TABLE IF NOT EXISTS r2_food_ingredient_preferences (ingredient TEXT PRIMARY KEY COLLATE NOCASE, satisfaction_sum REAL NOT NULL DEFAULT 0, rating_count INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL);"
        "CREATE TABLE IF NOT EXISTS r2_food_preferences (food_name TEXT PRIMARY KEY COLLATE NOCASE, satisfaction_sum REAL NOT NULL DEFAULT 0, rating_count INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL);"
        "CREATE TABLE IF NOT EXISTS r2_food_experience_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
        "INSERT OR IGNORE INTO r2_food_experience_meta(key,value) VALUES('schema_version','1');"
        "CREATE TABLE IF NOT EXISTS r2_reality_self (id INTEGER PRIMARY KEY CHECK(id=1), hunger REAL NOT NULL DEFAULT 0, satisfaction REAL NOT NULL DEFAULT 100, seconds_since_meal REAL NOT NULL DEFAULT 0, sleepiness REAL NOT NULL DEFAULT 0, energy REAL NOT NULL DEFAULT 100, last_tick INTEGER NOT NULL DEFAULT 0, updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_reality_self_facts (key TEXT PRIMARY KEY, value TEXT NOT NULL, evidence TEXT, updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_money_account (id INTEGER PRIMARY KEY CHECK(id=1),cash_cents INTEGER NOT NULL DEFAULT 0 CHECK(cash_cents>=0),bank_cents INTEGER NOT NULL DEFAULT 0 CHECK(bank_cents>=0),updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_money_transfer_journal (id INTEGER PRIMARY KEY CHECK(id=1),old_cash_cents INTEGER NOT NULL,old_bank_cents INTEGER NOT NULL,new_cash_cents INTEGER NOT NULL,new_bank_cents INTEGER NOT NULL,operation TEXT NOT NULL,phase TEXT NOT NULL CHECK(phase IN ('pending','committed')),created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_purchase_journal (id INTEGER PRIMARY KEY CHECK(id=1),old_cash_cents INTEGER NOT NULL,old_bank_cents INTEGER NOT NULL,new_cash_cents INTEGER NOT NULL,new_bank_cents INTEGER NOT NULL,item_name TEXT NOT NULL,item_description TEXT NOT NULL,destination TEXT NOT NULL,pre_quantity INTEGER NOT NULL,pre_container TEXT NOT NULL,phase TEXT NOT NULL CHECK(phase IN ('pending','committed')),created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
         "CREATE TABLE IF NOT EXISTS r2_inventory_transfer_journal (id INTEGER PRIMARY KEY CHECK(id=1),operation TEXT NOT NULL,item_name TEXT NOT NULL COLLATE NOCASE,reality_exists INTEGER NOT NULL,reality_description TEXT NOT NULL,reality_quantity INTEGER NOT NULL,reality_container TEXT NOT NULL,reality_owner TEXT NOT NULL,item_memory_max_id INTEGER NOT NULL,fridge_exists INTEGER NOT NULL,fridge_description TEXT NOT NULL,fridge_quantity INTEGER NOT NULL,fridge_fullness REAL NOT NULL,fridge_energy REAL NOT NULL,fridge_ingredients TEXT NOT NULL,fridge_taste TEXT NOT NULL,self_snapshot_valid INTEGER NOT NULL DEFAULT 0,self_hunger REAL NOT NULL DEFAULT 0,self_satisfaction REAL NOT NULL DEFAULT 100,self_seconds_since_meal REAL NOT NULL DEFAULT 0,self_sleepiness REAL NOT NULL DEFAULT 0,self_energy REAL NOT NULL DEFAULT 100,self_last_tick INTEGER NOT NULL DEFAULT 0,self_updated_at TEXT NOT NULL DEFAULT '',starvation_fact_exists INTEGER NOT NULL DEFAULT 0,starvation_fact_value TEXT NOT NULL DEFAULT '',starvation_fact_evidence TEXT NOT NULL DEFAULT '',food_experience_max_id INTEGER NOT NULL DEFAULT 0,phase TEXT NOT NULL CHECK(phase IN ('pending','committed')),created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_tv_state (id INTEGER PRIMARY KEY CHECK(id=1), power INTEGER NOT NULL DEFAULT 0 CHECK(power IN (0,1)), source_kind TEXT NOT NULL DEFAULT 'input', source_value INTEGER NOT NULL DEFAULT 1, updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_tv_devices (name TEXT PRIMARY KEY COLLATE NOCASE, connection_kind TEXT NOT NULL CHECK(connection_kind IN ('input','rf')), port INTEGER NOT NULL, connected INTEGER NOT NULL DEFAULT 1 CHECK(connected IN (0,1)), updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, CHECK((connection_kind='input' AND port BETWEEN 2 AND 4) OR (connection_kind='rf' AND port BETWEEN 2 AND 13)));"
        "CREATE UNIQUE INDEX IF NOT EXISTS r2_tv_one_device_per_port ON r2_tv_devices(connection_kind,port) WHERE connected=1;"
        "CREATE TABLE IF NOT EXISTS r2_tv_vcr_tapes (media_path TEXT PRIMARY KEY, position_seconds REAL NOT NULL DEFAULT 0 CHECK(position_seconds>=0), updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_tv_vcr_state (id INTEGER PRIMARY KEY CHECK(id=1), cassette_path TEXT, transport TEXT NOT NULL DEFAULT 'stop' CHECK(transport IN ('play','pause','stop')), updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, FOREIGN KEY(cassette_path) REFERENCES r2_tv_vcr_tapes(media_path));"
        "CREATE TABLE IF NOT EXISTS r2_reality_containers (name TEXT PRIMARY KEY, kind TEXT NOT NULL, description TEXT, parent TEXT, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "CREATE TABLE IF NOT EXISTS r2_reality_objects (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL COLLATE NOCASE UNIQUE, description TEXT, quantity INTEGER NOT NULL DEFAULT 1 CHECK(quantity>0), container TEXT NOT NULL DEFAULT 'room', owner TEXT NOT NULL DEFAULT 'R2', created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, FOREIGN KEY(container) REFERENCES r2_reality_containers(name));"
        "CREATE INDEX IF NOT EXISTS r2_reality_objects_container_idx ON r2_reality_objects(container);"
        "CREATE TABLE IF NOT EXISTS r2_reality_ticks (id INTEGER PRIMARY KEY AUTOINCREMENT, previous_tick INTEGER NOT NULL, current_tick INTEGER NOT NULL, elapsed_seconds INTEGER NOT NULL, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "INSERT OR IGNORE INTO r2_reality_containers(name,kind,description,parent) VALUES"
        "('world','world','The simulated world root',''),"
        "('outside','environment','The area outside R2''s home','world'),"
        "('home','location','R2''s home; room and fridge are located here','world'),"
        "('R2','person','R2 and his portable belongings','world'),"
        "('room','room','R2''s room','home'),"
        "('shelf','surface','The shelf in R2''s room','room'),"
        "('box','container','The general storage box in R2''s room','room'),"
        "('pockets','inventory','R2''s portable pockets','R2'),"
        "('wallet','inventory','R2''s wallet inside his pockets','pockets'),"
        "('fridge','container','The fridge in R2''s home','home');";
    if (exec_sql(schema) != 0) {
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    static const struct { const char *column; const char *definition; } transfer_journal_columns[] = {
        {"self_snapshot_valid", "INTEGER NOT NULL DEFAULT 0"},
        {"self_hunger", "REAL NOT NULL DEFAULT 0"},
        {"self_satisfaction", "REAL NOT NULL DEFAULT 100"},
        {"self_seconds_since_meal", "REAL NOT NULL DEFAULT 0"},
        {"self_sleepiness", "REAL NOT NULL DEFAULT 0"},
        {"self_energy", "REAL NOT NULL DEFAULT 100"},
        {"self_last_tick", "INTEGER NOT NULL DEFAULT 0"},
        {"self_updated_at", "TEXT NOT NULL DEFAULT ''"},
        {"starvation_fact_exists", "INTEGER NOT NULL DEFAULT 0"},
        {"starvation_fact_value", "TEXT NOT NULL DEFAULT ''"},
        {"starvation_fact_evidence", "TEXT NOT NULL DEFAULT ''"},
        {"food_experience_max_id", "INTEGER NOT NULL DEFAULT 0"},
        {"atomic_reality", "INTEGER NOT NULL DEFAULT 0"}
    };
    for (size_t i = 0; i < sizeof(transfer_journal_columns) / sizeof(transfer_journal_columns[0]); ++i) {
        if (reality_ensure_existing_column("r2_inventory_transfer_journal",
                transfer_journal_columns[i].column, transfer_journal_columns[i].definition) != 0) {
            fprintf(stderr, "[R2 Reality] Could not migrate inventory journal column %s.\n",
                    transfer_journal_columns[i].column);
            sqlite3_close(reality_db); reality_db = NULL;
            pthread_mutex_unlock(&reality_lock); return -1;
        }
    }
    if (backfill_reality_timestamps() != 0) {
        fprintf(stderr, "[R2 Reality] Could not backfill timestamps for upgraded tables.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    /* Upgrade old persistent self-state schemas in place. Missing fields are
       added with neutral defaults; existing hunger/energy/need values survive. */
    if (migrate_reality_self_schema() != 0) {
        fprintf(stderr, "[R2 Reality] Could not migrate persistent need-state schema.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    if (migrate_legacy_reality() != 0) {
        fprintf(stderr, "[R2 Reality] Legacy migration failed; refusing to discard old state.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    /* Seed absent rows after import. Existing dedicated rows are authoritative,
       while an actual legacy account (including an empty one) is already seeded. */
    if (exec_sql(
        "BEGIN IMMEDIATE;"
        "INSERT INTO r2_reality_meta(key,value) "
        "SELECT 'initial_cash_seeded',CASE WHEN EXISTS(SELECT 1 FROM r2_money_account WHERE id=1) "
        "THEN '1' ELSE '0' END WHERE 1 ON CONFLICT(key) DO NOTHING;"
        "INSERT OR IGNORE INTO r2_reality_meta(key,value) VALUES('world_elapsed_seconds','0');"
        "INSERT OR IGNORE INTO r2_reality_meta(key,value) VALUES('current_location','home');"
        "INSERT OR IGNORE INTO r2_money_account(id,cash_cents,bank_cents) VALUES(1,0,0);"
        "INSERT OR IGNORE INTO r2_tv_state(id,power,source_kind,source_value) VALUES(1,0,'input',1);"
        "INSERT OR IGNORE INTO r2_tv_vcr_state(id,cassette_path,transport) VALUES(1,NULL,'stop');"
        "INSERT OR IGNORE INTO r2_reality_self"
        "(id,hunger,satisfaction,seconds_since_meal,sleepiness,energy,last_tick) "
        "VALUES(1,0,100,0,0,100,strftime('%s','now'));"
        "UPDATE r2_reality_self SET updated_at=CURRENT_TIMESTAMP "
        "WHERE updated_at IS NULL OR updated_at='';"
        "COMMIT;") != 0) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        fprintf(stderr, "[R2 Reality] Could not initialize missing persistent state.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    /* Convert the old increasing-hunger scale to the intended decreasing
       fullness scale once, after importing any legacy Reality database. */
    if (migrate_hunger_fullness_semantics() != 0) {
        fprintf(stderr, "[R2 Reality] Could not migrate hunger/fullness semantics.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    /* Normalize existing containers and seed an absent TV only after legacy
       inventory import, so a default object cannot shadow its saved row. */
    if (exec_sql(
        "INSERT OR IGNORE INTO r2_reality_containers(name,kind,description,parent) VALUES"
        "('world','world','The simulated world root',''),"
        "('outside','environment','The area outside R2''s home','world'),"
        "('home','location','R2''s home; room and fridge are located here','world'),"
        "('R2','person','R2 and his portable belongings','world'),"
        "('room','room','R2''s room','home'),"
        "('shelf','surface','The shelf in R2''s room','room'),"
        "('box','container','The general storage box in R2''s room','room'),"
        "('pockets','inventory','R2''s portable pockets','R2'),"
        "('wallet','inventory','R2''s wallet inside his pockets','pockets'),"
        "('fridge','container','The fridge in R2''s home','home');"
        "UPDATE r2_reality_objects SET container='box' WHERE lower(container)='toy box';"
        "UPDATE r2_reality_containers SET parent='world' WHERE name IN ('outside','home','R2');"
        "UPDATE r2_reality_containers SET parent='home' WHERE name IN ('room','fridge');"
        "UPDATE r2_reality_containers SET parent='room' WHERE name IN ('shelf','box');"
        "UPDATE r2_reality_containers SET parent='R2' WHERE name='pockets';"
        "UPDATE r2_reality_containers SET parent='pockets' WHERE name='wallet';"
        "DELETE FROM r2_reality_containers WHERE lower(name)='toy box';"
        "INSERT OR IGNORE INTO r2_reality_objects(name,description,quantity,container,owner) "
        "VALUES('TV','CRT television with a built-in VCR and expandable external inputs.',1,'room','R2');") != 0) {
        fprintf(stderr, "[R2 Reality] Could not normalize persistent container hierarchy.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    if (remove_legacy_phantom_tracked_food() != 0) {
        fprintf(stderr, "[R2 Reality] Could not remove legacy phantom-food copies safely.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    sqlite3_stmt *seed_st = NULL;
    int cash_seeded = 0;
    int seed_rc = sqlite3_prepare_v2(
        reality_db,
        "SELECT value FROM r2_reality_meta WHERE key='initial_cash_seeded'",
        -1, &seed_st, NULL);
    if (seed_rc == SQLITE_OK) {
        seed_rc = sqlite3_step(seed_st);
        if (seed_rc == SQLITE_ROW) {
            const unsigned char *v = sqlite3_column_text(seed_st, 0);
            if (!v || (strcmp((const char *)v, "0") != 0 &&
                       strcmp((const char *)v, "1") != 0)) {
                seed_rc = SQLITE_CORRUPT;
            } else {
                cash_seeded = strcmp((const char *)v, "1") == 0;
                seed_rc = SQLITE_OK;
            }
        } else if (seed_rc == SQLITE_DONE) {
            seed_rc = SQLITE_NOTFOUND;
        }
    }
    if (seed_st) sqlite3_finalize(seed_st);
    if (seed_rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Reality] Could not read authoritative cash-seeding state; refusing to guess: %s\n",
                sqlite3_errmsg(reality_db));
        sqlite3_close(reality_db);
        reality_db = NULL;
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    if (money_initialize_files(cash_seeded) != 0) {
        fprintf(stderr, "[R2 Reality] Could not initialize authoritative wallet files.\n");
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    if (fridge_init() != 0) {
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    fridge_sync_mirrors();
    /* Restore both sides of any interrupted fridge/pocket transfer before exposing inventory. */
    if (inventory_transfer_recover_locked() != 0) {
        fprintf(stderr, "[R2 Reality] Pending inventory transfer recovery failed; refusing to start with ambiguous ownership.\n");
        r2_fridge_shutdown();
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }
    /* Resolve any purchase interrupted between physical payment and inventory persistence. */
    if (purchase_journal_recover() != 0) {
        fprintf(stderr, "[R2 Reality] Pending purchase recovery failed; refusing to start with ambiguous ownership.\n");
        r2_fridge_shutdown();
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock); return -1;
    }

    /* Catch up persistent world time as one checked transaction. */
    sqlite3_int64 last = 0;
    int catchup_rc = sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    int catchup_started = catchup_rc == SQLITE_OK;
    if (catchup_rc == SQLITE_OK && read_last_tick_locked(&last) != 0)
        catchup_rc = SQLITE_CORRUPT;
    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    /* Long forward downtime counts; a backward clock does not reset the
       already-accounted watermark. */
    if (catchup_rc == SQLITE_OK && now <= 0) catchup_rc = SQLITE_ERROR;
    if (catchup_rc == SQLITE_OK && last > 0 && now > last &&
        (update_hunger_locked((double)(now - last)) != 0 ||
         insert_tick_locked(last, now) != 0))
        catchup_rc = SQLITE_ERROR;
    if (catchup_rc == SQLITE_OK && now > last && write_last_tick_locked(now) != 0)
        catchup_rc = SQLITE_ERROR;
    if (catchup_rc == SQLITE_OK && record_starvation_owned() != 0)
        catchup_rc = SQLITE_ERROR;
    if (catchup_rc == SQLITE_OK)
        catchup_rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    if (catchup_rc != SQLITE_OK) {
        if (catchup_started && !sqlite3_get_autocommit(reality_db))
            (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        fprintf(stderr, "[R2 Reality] Persistent time catch-up failed; refusing partial startup state.\n");
        if (fridge_db) { sqlite3_close(fridge_db); fridge_db = NULL; }
        sqlite3_close(reality_db); reality_db = NULL;
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    sqlite3_stmt *loc_st = NULL;
    int location_rc = sqlite3_prepare_v2(
        reality_db,
        "SELECT value FROM r2_reality_meta WHERE key='current_location'",
        -1, &loc_st, NULL);
    if (location_rc == SQLITE_OK) {
        location_rc = sqlite3_step(loc_st);
        if (location_rc == SQLITE_ROW) {
            const unsigned char *v = sqlite3_column_text(loc_st, 0);
            if (!v) {
                location_rc = SQLITE_CORRUPT;
            } else if (!strcasecmp((const char *)v, "outside") ||
                       !strcasecmp((const char *)v, "away")) {
                reality_home_state = 0;
                location_rc = SQLITE_OK;
            } else if (!strcasecmp((const char *)v, "home")) {
                reality_home_state = 1;
                location_rc = SQLITE_OK;
            } else {
                location_rc = SQLITE_CORRUPT;
            }
        } else if (location_rc == SQLITE_DONE) {
            location_rc = SQLITE_NOTFOUND;
        }
    }
    if (loc_st) sqlite3_finalize(loc_st);
    if (location_rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Reality] Could not read a valid persistent location; refusing to assume home: %s\n",
                sqlite3_errmsg(reality_db));
        r2_fridge_shutdown();
        sqlite3_close(reality_db);
        reality_db = NULL;
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    reality_ready = 1;
    pthread_mutex_unlock(&reality_lock);
    if (r2_addiction_init() != 0) {
        fprintf(stderr,
                "[R2 Reality] Could not initialize required Addiction/preference history.\n");
        r2_reality_shutdown();
        return -1;
    }
    /* Life Log is initialized by the core before Reality. Do not expose a
       ready world with an unapplied named location change after a crash. */
    if (location_delivery_replay() != 0) {
        fprintf(stderr, "[R2 Reality] Named location delivery is pending; refusing inconsistent startup.\n");
        r2_reality_shutdown();
        return -1;
    }
    sync_room_mirrors();

    sqlite3_int64 carried_cash = 0, bank_cash = 0;
    pthread_mutex_lock(&reality_lock);
    int money_read_rc = money_read_locked(&carried_cash, &bank_cash);
    pthread_mutex_unlock(&reality_lock);
    if (money_read_rc != 0) {
        fprintf(stderr, "[R2 Reality] Could not refresh authoritative wallet state after initialization.\n");
        r2_reality_shutdown();
        return -1;
    }
    money_mirror_write(carried_cash, bank_cash);
    factual_delivery_replay();
    food_learning_replay();
    bridge_event("reality_engine_started", "R2's persistent reality engine started.",
        "Self-continuity and world-continuity are stored in dedicated r2_reality.db; Life Log and searchable memory remain in r2_memory.db. Physical hierarchy: room/shelf/box and piggybank under room; portable pockets/wallet and fixed home fridge under R2_Home; factual events in log/log.txt.", 0, 0);
    return 0;
}

void r2_reality_shutdown(void)
{
    /* Wait for any purchase to finish its cross-database commit before
       closing either Reality or fridge handles. Lock order matches mutators. */
    /* A named movement may be between its Reality and Life Log commits.
       Keep its original connection alive until delivery/acknowledgement
       finishes. Location changes and purchases share purchase_lock in
       this same location -> purchase -> Reality order. */
    pthread_mutex_lock(&location_transition_lock);
    pthread_mutex_lock(&purchase_lock);
    pthread_mutex_lock(&factual_replay_lock);
    pthread_mutex_lock(&food_learning_replay_lock);
    pthread_mutex_lock(&reality_lock);
    if (reality_db) {
        sqlite3_wal_checkpoint_v2(reality_db, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL);
        sqlite3_close(reality_db);
        reality_db = NULL;
    }
    r2_fridge_shutdown();
    reality_ready = 0;
    factual_log_cursor = 0;
    food_learning_cursor[0] = food_learning_cursor[1] = 0;
    pthread_mutex_unlock(&reality_lock);
    pthread_mutex_unlock(&food_learning_replay_lock);
    pthread_mutex_unlock(&factual_replay_lock);
    pthread_mutex_unlock(&purchase_lock);
    pthread_mutex_unlock(&location_transition_lock);
    r2_addiction_shutdown();
}

int r2_reality_is_initialized(void)
{
    pthread_mutex_lock(&reality_lock);
    int ready = reality_ready;
    pthread_mutex_unlock(&reality_lock);
    return ready;
}
/* The Reality location and its delivery intent are committed together. Life Log
 * lives in a different SQLite file: replay the intent until its idempotent
 * location transition is durable, and only then delete the intent. This is
 * deliberately called without reality_lock while entering Life Log. */
/* A pending named movement is authoritative only when its exact identity
 * and the committed effective home/away state agree. */
static int location_state_matches_locked(const char *location, int home)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT (SELECT value FROM r2_reality_meta WHERE key='current_location'),"
        "location,is_home FROM r2_location_delivery WHERE id=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int matches = rc == SQLITE_ROW &&
        reality_text_matches(st, 0, home ? "home" : "outside") &&
        reality_text_matches(st, 1, location) &&
        reality_integer_matches(st, 2, home);
    if (matches) matches = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return matches;
}

static int location_delivery_replay_locked(void)
{
    sqlite3_stmt *st = NULL;
    char *location = NULL;
    int home = 0;
    pthread_mutex_lock(&reality_lock);
    int rc = reality_ready && reality_db
        ? sqlite3_prepare_v2(reality_db,
            "SELECT location,is_home FROM r2_location_delivery WHERE id=1",
            -1, &st, NULL) : SQLITE_MISUSE;
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            const char *value = (const char *)sqlite3_column_text(st, 0);
            int length = sqlite3_column_bytes(st, 0);
            sqlite3_int64 stored_home = sqlite3_column_int64(st, 1);
            if (!value || sqlite3_column_type(st, 0) != SQLITE_TEXT ||
                length < 1 || length > 256 ||
                strlen(value) != (size_t)length ||
                sqlite3_column_type(st, 1) != SQLITE_INTEGER ||
                (stored_home != 0 && stored_home != 1))
                rc = SQLITE_MISMATCH;
            else {
                home = (int)stored_home;
                location = strdup(value);
                rc = location ? SQLITE_OK : SQLITE_NOMEM;
            }
        }
    }
    if (st && sqlite3_finalize(st) != SQLITE_OK && (rc == SQLITE_DONE || rc == SQLITE_OK))
        rc = SQLITE_ERROR;
    if (rc == SQLITE_OK && !location_state_matches_locked(location, home))
        rc = SQLITE_CONSTRAINT;
    pthread_mutex_unlock(&reality_lock);
    if (rc == SQLITE_DONE) return 0;
    if (rc != SQLITE_OK) {
        free(location);
        return -1;
    }
    int delivered = r2_log_location_transition(location, home);
    if (delivered != 0) { free(location); return -1; }

#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_LOCATION_STOP_AFTER_LOG_COMMIT")) {
        free(location);
        return -1;
    }
#endif
    pthread_mutex_lock(&reality_lock);
    int result = -1;
    if (reality_begin_write_locked()) {
        int verified = location_state_matches_locked(location, home);
        if (verified) {
            rc = sqlite3_exec(reality_db,
                "DELETE FROM r2_location_delivery WHERE id=1", NULL, NULL, NULL);
            verified = rc == SQLITE_OK && sqlite3_changes(reality_db) == 1;
        }
        if (verified) {
            st = NULL;
            rc = sqlite3_prepare_v2(reality_db,
                "SELECT value FROM r2_reality_meta WHERE key='current_location' "
                "AND NOT EXISTS(SELECT 1 FROM r2_location_delivery WHERE id=1)",
                -1, &st, NULL);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            verified = rc == SQLITE_ROW && reality_text_matches(st, 0, home ? "home" : "outside");
            sqlite3_finalize(st);
        }
        result = reality_finish_write_locked(verified);
    }
    pthread_mutex_unlock(&reality_lock);
    free(location);
    return result;
}

static int location_delivery_replay(void)
{
    pthread_mutex_lock(&location_transition_lock);
    int rc = location_delivery_replay_locked();
    pthread_mutex_unlock(&location_transition_lock);
    return rc;
}

/* Stage a named movement and its effective home/away status atomically in
 * Reality. A crash in either of the following windows will replay the exact
 * name and classification at startup without duplicating the Life Log event. */
int r2_reality_transition_location(const char *location, int home)
{
    if (!location || !*location || strlen(location) > 256 ||
        (home != 0 && home != 1))
        return -1;
    pthread_mutex_lock(&location_transition_lock);
    int result = location_delivery_replay_locked();
    if (result != 0) {
        pthread_mutex_unlock(&location_transition_lock);
        return -1;
    }
    pthread_mutex_lock(&purchase_lock);
    pthread_mutex_lock(&reality_lock);
    int rc = reality_ready && reality_db
        ? sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL)
        : SQLITE_MISUSE;
    int transaction_started = rc == SQLITE_OK;
    sqlite3_stmt *st = NULL;
    if (rc == SQLITE_OK)
        rc = sqlite3_prepare_v2(reality_db,
            "INSERT INTO r2_location_delivery(id,location,is_home) VALUES(1,?,?)",
            -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_text(st, 1, location, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, home);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
        rc = SQLITE_CONSTRAINT;
    if (st) sqlite3_finalize(st);
    st = NULL;
    if (rc == SQLITE_DONE)
        rc = sqlite3_prepare_v2(reality_db,
            "INSERT INTO r2_reality_meta(key,value) VALUES('current_location',?) "
            "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
            -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_text(st, 1, home ? "home" : "outside",
                               -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
        rc = SQLITE_CONSTRAINT;
    if (st) sqlite3_finalize(st);
    if (transaction_started)
        rc = reality_finish_write_locked(rc == SQLITE_DONE &&
            location_state_matches_locked(location, home)) == 0 ? SQLITE_OK : SQLITE_CONSTRAINT;
    if (rc == SQLITE_OK)
        __atomic_store_n(&reality_home_state, home, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&reality_lock);
    pthread_mutex_unlock(&purchase_lock);
    if (rc != SQLITE_OK) {
        pthread_mutex_unlock(&location_transition_lock);
        return -1;
    }
#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_LOCATION_STOP_AFTER_REALITY_COMMIT")) {
        pthread_mutex_unlock(&location_transition_lock);
        return 1;
    }
#endif
    result = location_delivery_replay_locked();
    pthread_mutex_unlock(&location_transition_lock);
    return result == 0 ? 0 : 1;
}

int r2_reality_set_location(int home)
{
    if (home != 0 && home != 1) return -1;
    /* Legacy direct callers cannot bypass an outstanding named movement
       delivery or race the two-store transition coordinator. */
    pthread_mutex_lock(&location_transition_lock);
    pthread_mutex_lock(&purchase_lock);
    pthread_mutex_lock(&reality_lock);
    int result = -1;
    if (reality_begin_write_locked()) {
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(reality_db,
            "SELECT 1 FROM r2_location_delivery WHERE id=1", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        sqlite3_finalize(st);
        st = NULL;
        if (rc == SQLITE_DONE) {
            rc = sqlite3_prepare_v2(reality_db,
                "INSERT INTO r2_reality_meta(key,value) VALUES('current_location',?) "
                "ON CONFLICT(key) DO UPDATE SET value=excluded.value", -1, &st, NULL);
            if (rc == SQLITE_OK) rc = bind_text(st, 1, home ? "home" : "outside") == 0
                ? sqlite3_step(st) : SQLITE_ERROR;
            if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1) rc = SQLITE_CONSTRAINT;
            sqlite3_finalize(st);
        }
        int verified = rc == SQLITE_DONE;
        if (verified) {
            st = NULL;
            rc = sqlite3_prepare_v2(reality_db,
                "SELECT value FROM r2_reality_meta WHERE key='current_location' "
                "AND NOT EXISTS(SELECT 1 FROM r2_location_delivery WHERE id=1)", -1, &st, NULL);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            verified = rc == SQLITE_ROW && reality_text_matches(st, 0, home ? "home" : "outside");
            sqlite3_finalize(st);
        }
        result = reality_finish_write_locked(verified);
        if (result == 0) __atomic_store_n(&reality_home_state, home, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&reality_lock);
    pthread_mutex_unlock(&purchase_lock);
    pthread_mutex_unlock(&location_transition_lock);
    return result;
}


/* Claim and enqueue both facts within the same transaction as the elapsed
 * clock. A meal reset never deletes an already-committed occurrence. */
static int record_starvation_owned(void)
{
    static const char key[] = "starvation_72h_logged";
    static const char evidence[] =
        "The modeled elapsed time since the last qualifying meal reached 72 hours.";
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT seconds_since_meal,(SELECT value FROM r2_reality_self_facts "
        "WHERE key='starvation_72h_logged') FROM r2_reality_self WHERE id=1",
        -1, &st, NULL);
    int valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW;
    double since_meal = 0.0;
    int already_logged = 0;
    if (valid) {
        int type = sqlite3_column_type(st, 0);
        since_meal = sqlite3_column_double(st, 0);
        valid = (type == SQLITE_INTEGER || type == SQLITE_FLOAT) &&
            isfinite(since_meal) && since_meal >= 0.0;
        already_logged = reality_text_matches(st, 1, "yes");
        valid = valid && (already_logged || reality_text_matches(st, 1, "no") ||
                          sqlite3_column_type(st, 1) == SQLITE_NULL) &&
            sqlite3_step(st) == SQLITE_DONE;
    }
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (!valid) return -1;
    if (since_meal < 72.0 * 3600.0 || already_logged) return 0;
    if (!write_self_fact_locked(key, "yes", evidence) ||
        factual_stagef_owned("self_state_updated",
            "R2 self-continuity updated: starvation_72h_logged = yes.",
            "State key=%s; value=yes; evidence=%s", key, evidence) != 0 ||
        factual_stage_owned("prolonged_starvation",
            "R2 reached 72 modeled hours without a qualifying meal.",
            "Hunger is near its maximum modeled level. This is a simulation state, not a claim of biological metabolism.",
            1, 1) != 0)
        return -1;
    return 0;
}

/* Caller owns purchase_lock. Resolve any retained pre-meal snapshot before
 * advancing time, and exclude new inventory transfers until the tick and
 * its starvation claim are complete. */
static int reality_tick_purchase_locked(void)
{
    sqlite3_int64 last = 0;
    pthread_mutex_lock(&reality_lock);
    if (!reality_ready || !reality_db || inventory_transfer_recover_locked() != 0) {
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    /* Sample after serialization so queued calls cannot regress the watermark. */
    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    int rc = now > 0 ? sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) : SQLITE_ERROR;
    int transaction_started = rc == SQLITE_OK;
    sqlite3_stmt *st = NULL;
    if (rc == SQLITE_OK && read_last_tick_locked(&last) != 0) rc = SQLITE_CORRUPT;
    if (rc == SQLITE_OK && last > 0 && now > last &&
        (update_hunger_locked((double)(now - last)) != 0 ||
         insert_tick_locked(last, now) != 0))
        rc = SQLITE_ERROR;
    if (rc == SQLITE_OK) {
        rc = sqlite3_prepare_v2(reality_db,
            "UPDATE r2_reality_item_memory SET precision='vague', exact_quantity=NULL, approximate_quantity=NULL, last_decay_at=? WHERE precision!='vague' AND collected_at<=?",
            -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = sqlite3_bind_int64(st, 1, now);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, now - 30 * 86400);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
        if (rc == SQLITE_DONE) rc = SQLITE_OK;
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_prepare_v2(reality_db,
            "UPDATE r2_reality_item_memory SET precision='approximate', approximate_quantity=MAX(1,CAST((exact_quantity+2)/5 AS INTEGER)*5), exact_quantity=NULL, last_decay_at=? WHERE precision='exact' AND collected_at<=?",
            -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = sqlite3_bind_int64(st, 1, now);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, now - 7 * 86400);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
        if (rc == SQLITE_DONE) rc = SQLITE_OK;
    }
    if (rc == SQLITE_OK && now > last && write_last_tick_locked(now) != 0)
        rc = SQLITE_ERROR;
    if (rc == SQLITE_OK && record_starvation_owned() != 0)
        rc = SQLITE_ERROR;
    if (transaction_started)
        rc = reality_finish_write_locked(rc == SQLITE_OK) == 0 ? SQLITE_OK : SQLITE_ERROR;
    pthread_mutex_unlock(&reality_lock);
    if (rc == SQLITE_OK) {
        factual_delivery_replay();
        food_learning_replay();
    }
    return rc == SQLITE_OK ? 0 : -1;
}

int r2_reality_tick(void)
{
    pthread_mutex_lock(&purchase_lock);
    int rc = reality_tick_purchase_locked();
    pthread_mutex_unlock(&purchase_lock);
    return rc;
}

static char *query_text(const char *sql, const char *arg)
{
    char *out = NULL;
    size_t length = 0;
    FILE *stream = open_memstream(&out, &length);
    if (!stream) return NULL;

    pthread_mutex_lock(&reality_lock);
    sqlite3_stmt *st = NULL;
    int rc = reality_ready && reality_db
        ? sqlite3_prepare_v2(reality_db, sql, -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK && arg)
        rc = sqlite3_bind_text(st, 1, arg, -1, SQLITE_TRANSIENT);
    int failed = rc != SQLITE_OK;
    while (!failed && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        const char *fields[3] = {0};
        for (int i = 0; i < 3; ++i) {
            fields[i] = (const char *)sqlite3_column_text(st, i);
            if (fields[i] ? strlen(fields[i]) != (size_t)sqlite3_column_bytes(st, i)
                          : sqlite3_column_type(st, i) != SQLITE_NULL) {
                failed = 1;
                break;
            }
        }
        if (!failed)
            failed = fprintf(stream, "%s%s%s%s%s%s\n",
                fields[0] ? fields[0] : "",
                fields[1] ? " — " : "", fields[1] ? fields[1] : "",
                fields[2] ? " (" : "", fields[2] ? fields[2] : "",
                fields[2] ? ")" : "") < 0;
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&reality_lock);
    if (fclose(stream) != 0) failed = 1;
    if (failed || rc != SQLITE_DONE) {
        free(out);
        return NULL;
    }
    if (length > 0) return out;
    free(out);
    return strdup("(nothing here yet)\n");
}

char *r2_reality_list(const char *container)
{
    const char *c = container && *container ? container : "room";
    if (!container_accessible(c))
        return strdup("Inaccessible while R2 is away from home; only pockets and wallet travel with him.");
    char sql[] = "SELECT name,description,printf('x%d in %s',quantity,container) FROM r2_reality_objects WHERE container=? ORDER BY name COLLATE NOCASE";
    return query_text(sql, c);
}

char *r2_reality_room_look(void)
{
    if (r2_reality_tick() != 0) return NULL;
    if (!reality_is_home()) {
        char *pockets = r2_reality_list("pockets");
        char *wallet = r2_reality_list("wallet");
        if (!pockets || !wallet) { free(pockets); free(wallet); return NULL; }
        char *out = NULL;
        if (asprintf(&out,
            "R2 IS AWAY FROM HOME\nHis room, shelf, storage box, and fridge are physically inaccessible until he returns home.\n"
            "PORTABLE INVENTORY\nPockets: %sWallet: %s", pockets, wallet) < 0)
            out = NULL;
        free(pockets); free(wallet);
        return out;
    }
    char *room = r2_reality_list("room");
    char *shelf = r2_reality_list("shelf");
    char *box = r2_reality_list("box");
    char *pockets = r2_reality_list("pockets");
    char *wallet = r2_reality_list("wallet");
    char *named = query_text("SELECT c.name,group_concat(o.name, ', '),printf('%d items',count(o.id)) FROM r2_reality_containers c LEFT JOIN r2_reality_objects o ON o.container=c.name WHERE c.parent='room' AND c.name NOT IN ('room','shelf','box') GROUP BY c.name ORDER BY c.name",NULL);
    if (!room || !shelf || !box || !pockets || !wallet || !named) {
        free(room); free(shelf); free(box); free(pockets); free(wallet); free(named); return NULL;
    }
    char *out = NULL;
    if (asprintf(&out,
        "R2'S ROOM\nRoom: %sShelf: %sBox: %sNamed containers in the room and their contents:\n%s"
        "SELF INVENTORY (outside the room)\nPockets: %sWallet (inside pockets): %s",
        room,shelf,box,named,pockets,wallet) < 0)
        out = NULL;
    free(room); free(shelf); free(box); free(pockets); free(wallet); free(named);
    return out;
}

/* One authoritative numeric snapshot for display and decision-making. */
static int read_needs_locked(double *hunger, double *since, double *sleepiness,
                             double *energy, double *satisfaction)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT hunger,seconds_since_meal,sleepiness,energy,satisfaction "
        "FROM r2_reality_self WHERE id=1", -1, &st, NULL);
    double values[5] = {0};
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            rc = SQLITE_OK;
            for (int i = 0; i < 5; ++i) {
                int type = sqlite3_column_type(st, i);
                if (type != SQLITE_INTEGER && type != SQLITE_FLOAT) {
                    rc = SQLITE_CORRUPT;
                    break;
                }
                values[i] = sqlite3_column_double(st, i);
            }
            if (rc == SQLITE_OK && sqlite3_step(st) != SQLITE_DONE)
                rc = SQLITE_CORRUPT;
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_NOTFOUND;
        }
    }
    if (sqlite3_finalize(st) != SQLITE_OK && rc == SQLITE_OK)
        rc = SQLITE_ERROR;
    if (rc != SQLITE_OK) return rc;
    for (int i = 0; i < 5; ++i)
        if (!isfinite(values[i]) || values[i] < 0.0) return SQLITE_CORRUPT;
    if (values[0] > 100.0 || values[2] > 100.0 ||
        values[3] > 100.0 || values[4] > 150.0)
        return SQLITE_CORRUPT;
    *hunger = values[0]; *since = values[1]; *sleepiness = values[2];
    *energy = values[3]; *satisfaction = values[4];
    return SQLITE_OK;
}

int r2_reality_needs_snapshot(double *fullness, double *sleepiness)
{
    if (!fullness || !sleepiness || r2_reality_tick() != 0) return -1;
    double hunger, since, sleepy, energy, satisfaction;
    pthread_mutex_lock(&reality_lock);
    int rc = reality_ready && reality_db ?
        read_needs_locked(&hunger, &since, &sleepy, &energy, &satisfaction) : SQLITE_MISUSE;
    pthread_mutex_unlock(&reality_lock);
    if (rc != SQLITE_OK) return -1;
    *fullness = hunger;
    *sleepiness = sleepy;
    return 0;
}

char *r2_reality_status(void)
{
    if (r2_reality_tick() != 0)
        return NULL;

    char *out = malloc(4096);
    if (!out)
        return NULL;

    pthread_mutex_lock(&reality_lock);
    if (!reality_ready || !reality_db) {
        pthread_mutex_unlock(&reality_lock);
        free(out);
        return NULL;
    }
    sqlite3_stmt *st = NULL;
    double hunger = 0.0, satisfaction = 0.0, since = 0.0;
    double sleepiness = 0.0, energy = 0.0;
    sqlite3_int64 world_elapsed = 0;
    int object_count = 0;
    int rc = read_needs_locked(&hunger, &since, &sleepiness, &energy, &satisfaction);

    if (rc == SQLITE_OK) {
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT count(*) FROM r2_reality_objects", -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = sqlite3_step(st);
            if (rc == SQLITE_ROW) {
                object_count = sqlite3_column_int(st, 0);
                rc = object_count >= 0 ? SQLITE_OK : SQLITE_CORRUPT;
            } else if (rc == SQLITE_DONE) {
                rc = SQLITE_NOTFOUND;
            }
        }
    }
    if (st) sqlite3_finalize(st);
    st = NULL;

    if (rc == SQLITE_OK && read_world_elapsed_locked(&world_elapsed) != 0)
        rc = SQLITE_CORRUPT;
    pthread_mutex_unlock(&reality_lock);

    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Reality] Could not build current needs/status from authoritative state; no synthetic defaults were used.\n");
        free(out);
        return NULL;
    }

    const char *hstate = hunger < 10 ? "starving" :
                         hunger < 25 ? "very hungry" :
                         hunger < 50 ? "hungry" :
                         hunger < 75 ? "getting hungry" : "satisfied";
    int written = snprintf(out, 4096,
        "SELF CONTINUITY\nSatisfaction: %5.1f/150\nHunger: %04.1f/100 (%s)\n"
        "Time since meal: %.1f hours\nSleepiness: %.1f/100\nEnergy: %.1f/100\n"
        "Modeled world time elapsed: %lld days, %lld hours\nObjects tracked in the world: %d\n"
        "Fullness (the 0..100 hunger meter) decreases steadily to zero over roughly three modeled hours without food; eating raises it according to the configured food fullness value. Satisfaction is a separate 0..150 measure. Sleepiness rises 12.5/hour and energy falls 10/hour while awake or asleep; sleep then restores energy and reduces sleepiness.\n"
        "After 72 hours without food, prolonged starvation is recorded; needs persist across restarts.\n",
        satisfaction, hunger, hstate, since / 3600.0, sleepiness, energy,
        (long long)(world_elapsed / 86400),
        (long long)((world_elapsed % 86400) / 3600), object_count);
    if (written < 0 || (size_t)written >= 4096) {
        free(out);
        return NULL;
    }
    return out;
}

/* libfaketime intentionally gives R2 a private 1999 clock. Age is a
 * real elapsed-time calculation, so read the host boot epoch and kernel
 * uptime rather than comparing the file's real birth time with R2's fake
 * wall clock. Both values come from procfs and are unaffected by LD_PRELOAD. */
static sqlite3_int64 real_epoch_seconds(void)
{
#ifdef SYS_clock_gettime
    /* Bypass the virtual wall clock and procfs boot-time rounding. */
    struct timespec real_time;
    if (syscall(SYS_clock_gettime, CLOCK_REALTIME, &real_time) == 0 && real_time.tv_sec > 0)
        return (sqlite3_int64)real_time.tv_sec;
#endif
    FILE *fp = fopen("/proc/stat", "r");
    if (!fp) return 0;
    char line[256];
    long long boot_epoch = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (sscanf(line, "btime %lld", &boot_epoch) == 1) break;
    }
    fclose(fp);
    if (boot_epoch <= 0) return 0;

    fp = fopen("/proc/uptime", "r");
    if (!fp) return 0;
    double uptime = 0.0;
    int parsed = fscanf(fp, "%lf", &uptime);
    fclose(fp);
    if (parsed != 1 || !isfinite(uptime) || uptime < 0.0 ||
        uptime >= (double)(INT64_MAX - boot_epoch)) return 0;
    return (sqlite3_int64)boot_epoch + (sqlite3_int64)uptime;
}

static int read_origin_locked(sqlite3_int64 *started)
{
    sqlite3_stmt *st = NULL;
    int rc = reality_db ? sqlite3_prepare_v2(reality_db,
        "SELECT value FROM r2_reality_meta WHERE key='original_conversation_birth_time'",
        -1, &st, NULL) : SQLITE_MISUSE;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (rc == SQLITE_ROW) {
        const char *value = (const char *)sqlite3_column_text(st, 0);
        int bytes = sqlite3_column_bytes(st, 0);
        if (value && bytes > 0 && strspn(value, "0123456789") == (size_t)bytes) {
            errno = 0;
            long long parsed = strtoll(value, NULL, 10);
            if (!errno && parsed > 0) {
                *started = (sqlite3_int64)parsed;
                result = 1;
            }
        }
    }
    sqlite3_finalize(st);
    return result;
}

char *r2_reality_age_context(void)
{
    static const char unavailable[] =
        "AGE: the persisted creation time is unavailable or invalid; age is not guessed.";
    const char original[] = R2_HOME "/r2_original_conversation.txt";
    sqlite3_int64 started = 0;
    pthread_mutex_lock(&reality_lock);
    int origin = read_origin_locked(&started);
    pthread_mutex_unlock(&reality_lock);
    if (origin < 0) return strdup(unavailable);
    if (origin == 0) {
        struct statx sx = {0};
        /* libfaketime can also shift timestamps returned by libc statx. */
        if (syscall(SYS_statx, AT_FDCWD, original, AT_STATX_SYNC_AS_STAT,
                    STATX_BTIME | STATX_TYPE, &sx) != 0) {
            if (errno == ENOENT)
                return strdup("AGE: original conversation file is not present yet; age is not established.");
            return strdup("AGE: the original conversation file cannot be inspected; age is not guessed.");
        }
        if (!(sx.stx_mask & STATX_BTIME) || !(sx.stx_mask & STATX_TYPE) ||
            !S_ISREG(sx.stx_mode) || sx.stx_btime.tv_sec <= 0)
            return strdup("AGE: the original conversation file has no usable creation time; age is not guessed.");

        char value[64];
        snprintf(value, sizeof(value), "%lld", (long long)sx.stx_btime.tv_sec);
        pthread_mutex_lock(&reality_lock);
        sqlite3_stmt *st = NULL;
        int rc = reality_db ? sqlite3_prepare_v2(reality_db,
            "INSERT OR IGNORE INTO r2_reality_meta(key,value) VALUES('original_conversation_birth_time',?)",
            -1, &st, NULL) : SQLITE_MISUSE;
        if (rc == SQLITE_OK && bind_text(st, 1, value) != 0) rc = SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        sqlite3_finalize(st);
        origin = rc == SQLITE_DONE ? read_origin_locked(&started) : -1;
        pthread_mutex_unlock(&reality_lock);
        if (origin != 1) return strdup(unavailable);
    }

    sqlite3_int64 now = real_epoch_seconds();
    if (now <= 0)
        return strdup("AGE: the host's real elapsed time is unavailable; age is not guessed from R2's private clock.");
    if (now < started)
        return strdup("AGE: the host's real time predates the stored creation time; age is not guessed.");
    sqlite3_int64 days = (now - started) / 86400;
    char out[256];
    if (days < 30) {
        snprintf(out, sizeof(out), "AGE: about %lld days since the original conversation file was created.",
                 (long long)days);
    } else if (days < 365) {
        double months = (double)days / 30.436875;
        if (months >= 5.5 && months <= 6.5)
            snprintf(out, sizeof(out), "AGE: about half a year old (%lld days).", (long long)days);
        else
            snprintf(out, sizeof(out), "AGE: about %d months old, measured from the original conversation file's creation time.",
                     (int)(months + 0.5));
    } else {
        int years = (int)(days / 365.2425);
        int months = (int)(((double)days - years * 365.2425) / 30.436875 + 0.5);
        if (months >= 12) { ++years; months = 0; }
        if (months)
            snprintf(out, sizeof(out), "AGE: about %d years and %d months old, measured from the original conversation file's creation time.",
                     years, months);
        else
            snprintf(out, sizeof(out), "AGE: about %d years old, measured from the original conversation file's creation time.", years);
    }
    return strdup(out);
}

char *r2_reality_context(void)
{
    char *status = r2_reality_status();
    char *room = r2_reality_room_look();
    char *facts = query_text("SELECT key,value,evidence FROM r2_reality_self_facts ORDER BY updated_at DESC LIMIT 40", NULL);
    char *items_memory = query_text(
        "WITH detailed AS (SELECT item_name,CASE precision WHEN 'exact' THEN printf('remembers collecting exactly %d',exact_quantity) ELSE printf('remembers collecting about %d',approximate_quantity) END AS memory,CASE precision WHEN 'exact' THEN printf('%d days ago',MAX(0,(strftime('%s','now')-collected_at)/86400)) ELSE printf('about %d weeks ago',MAX(1,ROUND((strftime('%s','now')-collected_at)/604800.0))) END AS timing,collected_at FROM r2_reality_item_memory WHERE precision IN ('exact','approximate')), vague AS (SELECT item_name,'remembers collecting some; exact quantity and timing have faded' AS memory,'older vague memory' AS timing,MAX(collected_at) AS collected_at FROM r2_reality_item_memory WHERE precision='vague' GROUP BY item_name) SELECT item_name,memory,timing FROM (SELECT * FROM detailed UNION ALL SELECT * FROM vague) ORDER BY collected_at DESC LIMIT 80", NULL);
    char *food_preferences = query_text("SELECT ingredient,printf('average enjoyment rating %.2f/2',satisfaction_sum/rating_count),printf('%d ratings',rating_count) FROM r2_food_ingredient_preferences WHERE rating_count>0 ORDER BY satisfaction_sum*1.0/rating_count DESC LIMIT 24", NULL);
    char *food_experiences = query_text("SELECT food_name,printf('enjoyment rating %+d/2',satisfaction),notes FROM r2_food_experiences WHERE satisfaction IS NOT NULL ORDER BY eaten_at DESC LIMIT 20", NULL);
    char *foods = food_metrics_context();
    char *fridge=r2_fridge_context(); char *age=r2_reality_age_context(); char *money=r2_reality_money_context();
    char *recent_log=r2_log_recent(5);
    char *visual_memory=r2_visual_recent(2);
    /* Keep the combined context usable when one optional subsystem query
       fails. Each fallback explicitly marks the missing evidence so the model
       cannot mistake unavailable state for an empty inventory or known fact. */
    if(!status) status=strdup("CURRENT SELF-STATE UNAVAILABLE: the live needs/status query failed. Do not infer hunger, sleepiness, energy, or elapsed time.");
    if(!room) room=strdup("ROOM AND INVENTORY STATE UNAVAILABLE: the current inventory query failed. Do not infer what objects exist or are accessible, and do not take inventory-dependent actions.");
    if(!facts) facts=strdup("Self-continuity facts are unavailable because their database query failed.");
    if(!items_memory) items_memory=strdup("Collection memories are unavailable because their database query failed; do not infer past collection history.");
    if(!food_preferences) food_preferences=strdup("Learned food and ingredient preferences are unavailable because their query failed.");
    if(!food_experiences) food_experiences=strdup("Food-experience history unavailable: the query failed. Do not infer a rating or eating experience.");
    if(!foods) foods=strdup("Food metrics unavailable: do not guess fullness, energy, ingredients, or taste.");
    if(!fridge) fridge=strdup("FRIDGE STATE UNAVAILABLE: the fridge database/query failed. Do not assume stock exists or attempt a fridge-eat action until stock can be verified.");
    if(!age) age=strdup("Age evidence is unavailable; do not guess age.");
    if(!money) money=strdup("MONEY STATE UNAVAILABLE: the wallet/bank query failed. Do not claim balances or perform a transaction based on an assumed balance.");
    if(!recent_log) recent_log=strdup("Recent Life Log evidence is unavailable.");
    if(!visual_memory) visual_memory=strdup("No stored visual observations are available.");
    if(!status||!room||!facts||!items_memory||!food_preferences||!food_experiences||!foods||!fridge||!age||!money||!recent_log||!visual_memory){
        free(status);free(room);free(fridge);free(facts);free(items_memory);free(food_preferences);free(food_experiences);free(foods);free(age);free(money);free(recent_log);free(visual_memory);return NULL;}
    char *out = NULL;
    if (asprintf(&out,
        "PERSISTENT REALITY CONTEXT (authoritative database state; do not invent changes):\n"
        "%s\n%s\n%s\n%s\n%s\nRECENT LIFE LOG EVIDENCE (events and observations; not automatically current):\n%s\nRECENT VISUAL EXPERIENCES (actual stored observations; not necessarily current):\n%s\nRECENT SELF-CONTINUITY FACTS (up to 40 newest; older facts remain stored):\n%s\nCOLLECTION MEMORIES (precision intentionally fades; not current inventory):\n%s\nLEARNED FOOD/INGREDIENT PREFERENCES (top 24 by average rating; full history remains stored):\n%s\nRECENT RATED FOOD EXPERIENCES:\n%s\nAVAILABLE FOOD METRICS:\n%s\n"
        "WORLD ACTIONS: Put one action on its own line. Use [WORLD] look to inspect the room; "
        "[WORLD] add|name|description|container|quantity to collect/add a stack (adds to an existing stack and records a collection memory); "
        "[WORLD] move|name|container to relocate an existing item without counting a new collection; [WORLD] remove|name to remove it; "
        "[WORLD] eat|food|auto to update hunger using the authoritative XML metric; "
        "[WORLD] sleep|hours to advance sleep recovery and trigger a private dream simulation; "
        "[WORLD] dream|description to record a reported dream; "
        "[WORLD] ratefood|food|-2..2|reason to rate the most recent unrated eating experience. "
        "[WORLD] self|key|value|evidence to record a self-state fact. "
        "[WORLD] fridge|look to inspect fridge stock; [WORLD] fridge_take|food to move one item into pockets; [WORLD] fridge_eat|food to eat directly from fridge stock without consuming a similarly named pocket item; [WORLD] fridge_store|food to move a tracked inventory item into fridge stock. "
        "The fridge is physically at home, outside the room (a sibling of room/ and pockets/), and is accessible only while R2 is home. Its stock is stored in a separate r2_fridge.db; an empty fridge stays empty until food is explicitly added or stored. Never infer that food exists merely because R2 is hungry. "
        "Food metrics live in room/food_metrics.xml; each food can define fullness, energy, ingredients (comma-separated), and taste (sensory description). Use only listed metrics and auto rather than guessing. "
        "Containers: room, shelf, and one storage box; pockets are portable anywhere, the fridge is a fixed home object, and the wallet is inside pockets. While away from home, R2 may access only pockets and wallet; room objects and fridge stock require returning home. The old toy box is the same box and is normalized into it. Named containers can be created by moving an item to a new container name. "
        "Food fullness points are modeled values, not measured biological facts. The hunger/fullness meter drains over about three hours without food and eating raises it. Sleep advances needs and world time. "
        "Dreams are stored as simulated reports, not waking facts. Ask before moving or deleting a user's important item. "
        "CHOICE LAB: Consider any possible option, action, object, or decision; there is no fixed menu. Compare alternatives using needs, memories, self-facts, preferences, and available evidence. "
        "ALTERNATE-SELF / CHOICE LAB: consider any possible option or action, not a fixed menu. [ALTERNATE_LIST] lists stored what-if branches; [ALTERNATE_SHOW] id inspects one; [ALTERNATE_COMPARE] id id compares two. To persist a useful hypothetical, emit [ALTERNATE_CREATE] name|scenario|assumptions|predicted outcome|conclusion|optional evidence event ID [END ALTERNATE_CREATE]. Use it when the user asks to save a what-if or when comparing distinct plausible futures would help; a branch is a hypothesis, never a factual event. Use [ALTERNATE_RETAIN] id or [ALTERNATE_DISCARD] id only when explicitly asked. Never promote predicted outcomes into real memories; retained hypotheses remain hypotheses. "
        "SENSORY COUNTERFACTUALS: Imagine what a hypothetical view, sound, taste, smell, or touch might reveal without activating Eyes/Ears, changing the world, or claiming an actual sensation. Label imagined details as predictions. Ask 'what if I looked over here?' or 'would I still like X if I knew Y?' Use recent Life Log observations, stored visual experiences, learned preferences, and food/ingredient/taste metrics; distinguish evidence from guesses and update preferences only after real experience or explicit feedback. The current Ears subsystem can log audio source/sample activity without interpreting sound content; do not claim to recognize a sound unless an actual description or transcript exists. "
        "MONEY: cash is carried money; bank is stored in room/piggybank/. When the user explicitly says R2 receives money, use [WORLD] money_receive|amount; use [WORLD] money_deposit|amount, [WORLD] money_withdraw|amount, or [WORLD] buy|item|price|description|container. If R2 accepts an offer to buy something, transact only when its price is explicitly known; never invent a price or stock, and ask for the price if missing. A purchase goes to the named destination; use pockets for goods to carry to the fridge, and room for furniture placed in the room. A free gift is not a purchase. No stock, starting funds, or prices are hardcoded. "
        "Do not claim an action succeeded unless the action result confirms it.",
        status, room, fridge, age, money, recent_log, visual_memory, facts, items_memory, food_preferences, food_experiences, foods) < 0)
        out = NULL;
    free(status); free(room); free(fridge); free(facts); free(items_memory); free(food_preferences); free(food_experiences); free(foods); free(age); free(money); free(recent_log); free(visual_memory);
    return out;
}

static void canonical_container_name(const char *input, char *out, size_t cap)
{
    if (!input || !*input) input = "room";
    if (!strcasecmp(input, "toy box")) input = "box";
    else if (!strcasecmp(input, "pocket")) input = "pockets";
    if (cap) snprintf(out, cap, "%s", input);
}

static const char *container_parent_name(const char *container)
{
    if (!strcasecmp(container, "room") || !strcasecmp(container, "fridge")) return "home";
    if (!strcasecmp(container, "pockets")) return "R2";
    if (!strcasecmp(container, "wallet")) return "pockets";
    if (!strcasecmp(container, "home") || !strcasecmp(container, "R2")) return "world";
    if (!strcasecmp(container, "outside") || !strcasecmp(container, "world")) return "";
    return "room";
}

static int container_is_inventory(const char *container)
{
    return !strcasecmp(container, "pockets") || !strcasecmp(container, "wallet");
}

static int reality_add_item_internal(const char *name, const char *description,
                                     const char *container, int quantity, int from_fridge)
{
    if(!name || !*name || strlen(name)>REALITY_MAX_TEXT ||
       (container && strlen(container)>REALITY_MAX_TEXT) || quantity < 1)
        return -1;
    char canonical_container[REALITY_MAX_TEXT + 1];
    canonical_container_name(container, canonical_container, sizeof(canonical_container));
    container = canonical_container;
    if (!strcasecmp(container, "fridge")) {
        if (!r2_reality_is_initialized() || !reality_is_home()) return -1;
        R2FoodMetric metric;
        int rc = -1;
        if (load_food_metric(name, &metric) > 0 && metric.fullness >= 0.0)
            rc = fridge_add_item_internal(name, description, quantity,
                    metric.fullness, metric.energy, metric.ingredients, metric.taste);
        free(metric.line);
        return rc;
    }
    if(!r2_reality_is_initialized() || !container_accessible(container)) return -1;
    char old_container[REALITY_MAX_TEXT + 1] = {0};
    int total_quantity = quantity;
    pthread_mutex_lock(&reality_lock);
    int rc = sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }

    sqlite3_int64 prior_quantity = 0;
    sqlite3_stmt *prior = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "SELECT container,quantity FROM r2_reality_objects WHERE name=? COLLATE NOCASE",
        -1, &prior, NULL);
    if (rc == SQLITE_OK) {
        rc = bind_text(prior, 1, name) == 0 ? sqlite3_step(prior) : SQLITE_ERROR;
        if (rc == SQLITE_ROW) {
            const unsigned char *oc = sqlite3_column_text(prior, 0);
            if (oc) snprintf(old_container, sizeof(old_container), "%s", (const char *)oc);
            prior_quantity = sqlite3_column_int64(prior, 1);
            rc = SQLITE_DONE;
        }
    }
    if (prior) sqlite3_finalize(prior);
    if (rc != SQLITE_DONE) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    if (prior_quantity < 0 || prior_quantity > (sqlite3_int64)INT_MAX - quantity) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    if (*old_container && !container_accessible(old_container)) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    /* Object names identify a stack in the canonical Reality database. An
       add/collect operation may increase that stack only where it already is;
       silently changing its container would move every existing unit when
       collecting one more unit. Moving a stack is an explicit move action. */
    if (*old_container && strcasecmp(old_container, container) != 0) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        pthread_mutex_unlock(&reality_lock);
        fprintf(stderr,
                "[R2 Reality] Refusing to add '%s' in '%s': the existing stack is in '%s'. "
                "Use an explicit move or a distinct item name.\n",
                name, container, old_container);
        return -1;
    }

    sqlite3_stmt *st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_reality_containers(name,kind,description,parent) VALUES(?,?,?,?) ON CONFLICT(name) DO NOTHING",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, container) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 2, container_is_inventory(container) ? "inventory" : "container") == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 3, "Persistent object container") == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 4, container_parent_name(container)) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (st) sqlite3_finalize(st);
    st = NULL;

    if (rc == SQLITE_DONE)
        rc = sqlite3_prepare_v2(reality_db,
            "INSERT INTO r2_reality_objects(name,description,quantity,container,owner) VALUES(?,?,?,?, 'R2') "
            "ON CONFLICT(name) DO UPDATE SET description=excluded.description,quantity=r2_reality_objects.quantity+excluded.quantity,container=excluded.container,updated_at=CURRENT_TIMESTAMP",
            -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 2, description) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, quantity);
    if (rc == SQLITE_OK) rc = bind_text(st, 4, container) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
        rc = SQLITE_CONSTRAINT;
    if (st) sqlite3_finalize(st);
    st = NULL;

    if (rc == SQLITE_DONE) {
        rc = sqlite3_prepare_v2(reality_db,
            "INSERT INTO r2_reality_item_memory(item_name,description,exact_quantity,precision,collected_at,last_decay_at) VALUES(?,?,?,'exact',?,?)",
            -1, &st, NULL);
        if (rc == SQLITE_OK) {
            sqlite3_int64 collected = (sqlite3_int64)time(NULL);
            rc = bind_text(st, 1, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = bind_text(st, 2, description) == 0 ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, quantity);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 4, collected);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, collected);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
        }
        if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
            rc = SQLITE_CONSTRAINT;
        if (st) sqlite3_finalize(st);
        st = NULL;
    }

    if (rc == SQLITE_DONE) {
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT quantity FROM r2_reality_objects WHERE name=? COLLATE NOCASE",
            -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = bind_text(st, 1, name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
            if (rc == SQLITE_ROW) {
                sqlite3_int64 stored_quantity = sqlite3_column_int64(st, 0);
                if (stored_quantity != prior_quantity + quantity)
                    rc = SQLITE_CONSTRAINT;
                else {
                    total_quantity = (int)stored_quantity;
                    rc = SQLITE_DONE;
                }
            }
        }
        if (st) sqlite3_finalize(st);
    }

    char summary[REALITY_MAX_TEXT + 128];
    int length = snprintf(summary, sizeof(summary), "R2 recorded item '%s' in %s.", name, container);
    if (length < 0 || (size_t)length >= sizeof(summary))
        snprintf(summary, sizeof(summary), "R2 recorded item '%s' in his tracked world.", name);
    if (rc == SQLITE_DONE && from_fridge) {
        char transfer_summary[REALITY_MAX_TEXT + 128];
        snprintf(transfer_summary, sizeof(transfer_summary), "R2 took %s from the fridge into his pockets.", name);
        if (factual_stagef_owned("object_added", summary,
                "Item=%s; description=%s; container=%s; quantity=%d",
                name, description ? description : "", container, quantity) != 0 ||
            factual_stagef_owned("fridge_item_taken", transfer_summary,
                "Food=%s; source=fridge database; destination=pockets; one verified stock unit consumed.",
                name) != 0)
            rc = SQLITE_ERROR;
        else
            rc = inventory_transfer_commit_owned("take_from_fridge", name);
    }
    int result = reality_finish_write_locked(rc == SQLITE_DONE);
    pthread_mutex_unlock(&reality_lock);
    if (result != 0) return -1;
    if (*old_container) mirror_remove(name, old_container);
    if (mirror_write(name, description, total_quantity, container) != 0)
        fprintf(stderr, "[R2 Reality] Database saved, but room mirror file could not be updated for '%s'.\n", name);
    if (from_fridge) {
        if (r2_diary_active()) r2_diary_write(summary);
    } else {
        bridge_eventf("object_added", summary, 1, 1,
                      "Item=%s; description=%s; container=%s; quantity=%d",
                      name, description ? description : "", container, quantity);
    }
    return 0;
}
int r2_reality_add_item(const char *name, const char *description,
                        const char *container, int quantity)
{
    if (description && strlen(description) > REALITY_MAX_TEXT)
        return -1;
    pthread_mutex_lock(&purchase_lock);
    int rc = inventory_prepare_mutation();
    if (rc == 0) rc = reality_add_item_internal(name, description, container, quantity, 0);
    pthread_mutex_unlock(&purchase_lock);
    return rc;
}


static int reality_move_item_to_fridge(const char *name)
{
    if (!name || !*name || !r2_reality_is_initialized() || !reality_is_home() ||
        !container_accessible("fridge"))
        return -1;

    R2FoodMetric metric;
    if (load_food_metric(name, &metric) <= 0 || metric.fullness < 0.0) {
        free(metric.line);
        return -1;
    }

    InventoryTransferSnapshot snapshot = {0};
    pthread_mutex_lock(&reality_lock);
    int rc = inventory_transfer_recover_locked();
    if (rc == 0) rc = inventory_transfer_snapshot_locked(name, &snapshot);
    if (rc == 0 && (!snapshot.reality_exists || snapshot.reality_quantity < 1 ||
                    !*snapshot.reality_container ||
                    !strcasecmp(snapshot.reality_container, "fridge") ||
                    !container_accessible(snapshot.reality_container)))
        rc = -1;
    if (rc == 0)
        rc = inventory_transfer_journal_begin_locked("move_to_fridge", &snapshot);
    pthread_mutex_unlock(&reality_lock);
    if (rc != 0) {
        inventory_transfer_snapshot_free(&snapshot);
        free(metric.line);
        return -1;
    }
    rc = fridge_add_item_internal(name, snapshot.reality_description,
                           snapshot.reality_quantity, metric.fullness, metric.energy,
                           metric.ingredients, metric.taste);
    free(metric.line);
    if (rc != 0) {
        inventory_transfer_snapshot_free(&snapshot);
        if (inventory_transfer_recover() != 0)
            fprintf(stderr, "[R2 Reality] CRITICAL: failed fridge-add rollback for '%s' is pending recovery.\n", name);
        return -1;
    }

#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_INVENTORY_CRASH_AFTER_FRIDGE_ADD")) {
        /* Leave the pending journal exactly as a process crash would. */
        inventory_transfer_snapshot_free(&snapshot);
        return -1;
    }
#endif

    if (reality_remove_item_internal(name, 1) != 0) {
        inventory_transfer_snapshot_free(&snapshot);
        if (inventory_transfer_recover() != 0)
            fprintf(stderr, "[R2 Reality] CRITICAL: failed move rollback for '%s' is pending recovery.\n", name);
        return -1;
    }
#ifdef R2_INVENTORY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_INVENTORY_CRASH_AFTER_FRIDGE_STORE_COMMIT")) {
        inventory_transfer_snapshot_free(&snapshot);
        return -1;
    }
#endif
    if (inventory_transfer_journal_clear() != 0)
        fprintf(stderr, "[R2 Reality] Committed transfer journal retained for startup cleanup ('%s').\n", name);

    factual_delivery_replay();
    inventory_transfer_snapshot_free(&snapshot);
    return 0;
}

/* Call under reality_lock while the inventory write transaction is open. */
static int read_tracked_item(const char *name, char **container,
                             char **description, int *quantity)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT container,description,quantity FROM r2_reality_objects WHERE name=? COLLATE NOCASE",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(st);
        return -1;
    }
    rc = inventory_read_text(st, 0, container);
    if (rc == SQLITE_OK) rc = inventory_read_text(st, 1, description);
    if (rc == SQLITE_OK) rc = inventory_read_quantity(st, 2, quantity);
    sqlite3_finalize(st);
    return rc == SQLITE_OK && *quantity > 0 && **container ? 0 : -1;
}

static int reality_move_item_internal(const char *name,const char *container)
{
    if(!name||!*name||!container||!*container||strlen(name)>REALITY_MAX_TEXT||strlen(container)>REALITY_MAX_TEXT||!r2_reality_is_initialized()) return -1;
    char canonical_container[REALITY_MAX_TEXT + 1];
    canonical_container_name(container, canonical_container, sizeof(canonical_container));
    container = canonical_container;
    if (!strcasecmp(container, "fridge"))
        return reality_move_item_to_fridge(name);
    char *old_container = NULL;
    char *old_description = NULL;
    int old_quantity = 1;
    pthread_mutex_lock(&reality_lock);
    int rc = sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }

    if (read_tracked_item(name, &old_container, &old_description, &old_quantity) != 0 ||
        !container_accessible(old_container) || !container_accessible(container)) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        pthread_mutex_unlock(&reality_lock);
        free(old_container);
        free(old_description);
        return -1;
    }

    sqlite3_stmt *st = NULL;
    rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_reality_containers(name,kind,description,parent) VALUES(?,?,?,?) ON CONFLICT(name) DO NOTHING",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, container) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 2, container_is_inventory(container) ? "inventory" : "container") == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 3, "Persistent object container") == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 4, container_parent_name(container)) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (st) sqlite3_finalize(st);
    st = NULL;

    if (rc == SQLITE_DONE)
        rc = sqlite3_prepare_v2(reality_db,
            "UPDATE r2_reality_objects SET container=?,updated_at=CURRENT_TIMESTAMP WHERE name=? COLLATE NOCASE",
            -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, container) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 2, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) == 0)
        rc = SQLITE_NOTFOUND;
    if (st) sqlite3_finalize(st);

    if (rc == SQLITE_DONE) {
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK)
            (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    } else {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    }
    pthread_mutex_unlock(&reality_lock);
    if (rc == SQLITE_OK) {
        mirror_remove(name, old_container);
        if (mirror_write(name, old_description, old_quantity, container) != 0)
            fprintf(stderr, "[R2 Reality] Database saved, but room mirror file could not be updated for '%s'.\n", name);
    }
    free(old_container);
    free(old_description);
    if (rc != SQLITE_OK) return -1;
    char summary[REALITY_MAX_TEXT + 128];
    int length = snprintf(summary, sizeof(summary), "R2 moved '%s' to %s.", name, container);
    if (length < 0 || (size_t)length >= sizeof(summary))
        snprintf(summary, sizeof(summary), "R2 moved '%s'.", name);
    bridge_eventf("object_moved", summary, 1, 1, "Object=%s; destination=%s", name, container);
    return 0;
}

int r2_reality_move_item(const char *name, const char *container)
{
    pthread_mutex_lock(&purchase_lock);
    int rc = inventory_prepare_mutation();
    if (rc == 0) rc = reality_move_item_internal(name, container);
    pthread_mutex_unlock(&purchase_lock);
    return rc;
}

static int reality_remove_item_internal(const char *name, int to_fridge)
{
    if(!name||!*name||!r2_reality_is_initialized())return -1;
    char *old_container = NULL;
    int old_quantity = 0;
    pthread_mutex_lock(&reality_lock);
    if (!reality_begin_write_locked()) {
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    sqlite3_stmt *prior = NULL;
    int prior_rc = sqlite3_prepare_v2(reality_db, "SELECT container,quantity FROM r2_reality_objects WHERE name=? COLLATE NOCASE", -1, &prior, NULL);
    if (prior_rc == SQLITE_OK) prior_rc = bind_text(prior, 1, name) == 0 ? sqlite3_step(prior) : SQLITE_ERROR;
    if (prior_rc == SQLITE_ROW) {
        if (inventory_read_text(prior, 0, &old_container) != SQLITE_OK ||
            (to_fridge && (inventory_read_quantity(prior, 1, &old_quantity) != SQLITE_OK ||
                          old_quantity < 1)))
            prior_rc = SQLITE_ERROR;
    }
    if (prior) sqlite3_finalize(prior);
    if (prior_rc != SQLITE_ROW || !old_container || !*old_container ||
        !container_accessible(old_container)) {
        (void)reality_finish_write_locked(0);
        pthread_mutex_unlock(&reality_lock);
        free(old_container);
        return -1;
    }
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(reality_db,"DELETE FROM r2_reality_objects WHERE name=? COLLATE NOCASE",-1,&st,NULL);
    if(rc==SQLITE_OK)rc=bind_text(st,1,name)==0?sqlite3_step(st):SQLITE_ERROR;
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1) rc = SQLITE_NOTFOUND;
    if (sqlite3_finalize(st) != SQLITE_OK && rc == SQLITE_DONE) rc = SQLITE_ERROR;
    char summary[REALITY_MAX_TEXT + 128];
    int length = snprintf(summary, sizeof(summary),
                          "R2 removed '%s' from his tracked world.", name);
    const char *removal_summary = length >= 0 && (size_t)length < sizeof(summary)
        ? summary : "R2 removed an object from his tracked world.";
    if (rc == SQLITE_DONE && to_fridge) {
        char transfer_summary[REALITY_MAX_TEXT + 128];
        snprintf(transfer_summary, sizeof(transfer_summary), "R2 stored %s in the fridge.", name);
        if (factual_stagef_owned("object_removed", removal_summary,
                "Object=%s; previous container=%s", name, old_container) != 0 ||
            factual_stagef_owned("fridge_item_stored", transfer_summary,
                "Object=%s; source container=%s; quantity=%d; destination=separate fridge database.",
                name, old_container, old_quantity) != 0)
            rc = SQLITE_ERROR;
        else
            rc = inventory_transfer_commit_owned("move_to_fridge", name);
    }
    int result = reality_finish_write_locked(rc == SQLITE_DONE);
    pthread_mutex_unlock(&reality_lock);
    if (result == 0) {
        mirror_remove(name, old_container);
        if (to_fridge) {
            if (r2_diary_active()) r2_diary_write(removal_summary);
        } else {
            bridge_eventf("object_removed", removal_summary,
                          1, 1, "Object=%s; previous container=%s", name, old_container);
        }
    }
    free(old_container);
    return result;
}


int r2_reality_remove_item(const char *name)
{
    pthread_mutex_lock(&purchase_lock);
    int rc = inventory_prepare_mutation();
    if (rc == 0) rc = reality_remove_item_internal(name, 0);
    pthread_mutex_unlock(&purchase_lock);
    return rc;
}


/* Convert the learned -2..+2 subjective food rating into the shared
 * 0..100 enjoyment scale used by the habit evaluator. Fullness/satiety is
 * deliberately independent; unrated food starts neutral, not pre-liked. */
/* The source owns the learned score and the transaction ordering. -1 in
 * the output means no ratings, never a failed database read. */
static int food_preference_enjoyment_score_locked(const char *food, int *score)
{
    *score = -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT satisfaction_sum,rating_count FROM r2_food_preferences "
        "WHERE food_name=? COLLATE NOCASE", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, food) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) {
        int sum_type = sqlite3_column_type(st, 0);
        double sum = sqlite3_column_double(st, 0);
        sqlite3_int64 count = sqlite3_column_int64(st, 1);
        if ((sum_type != SQLITE_INTEGER && sum_type != SQLITE_FLOAT) ||
            sqlite3_column_type(st, 1) != SQLITE_INTEGER || !isfinite(sum) ||
            count < 0 || (count == 0 && sum != 0.0))
            rc = SQLITE_CORRUPT;
        else {
            if (count > 0) {
                double average = sum / (double)count;
                *score = (int)lround(50.0 + fmax(-2.0, fmin(2.0, average)) * 25.0);
            }
            rc = sqlite3_step(st);
            if (rc == SQLITE_ROW) rc = SQLITE_CONSTRAINT;
        }
    }
    if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
    return rc == SQLITE_DONE ? 0 : -1;
}

/* Source receipts remain attached to the exact experience even after both
 * destinations acknowledge. Old experiences are never backfilled. */
typedef struct {
    sqlite3_int64 id, experience_id, occurred_at;
    char key[33], food[REALITY_MAX_TEXT + 1];
    int is_rating, score, reward_done, addiction_done;
    char *details;
} FoodLearningDelivery;

#define FOOD_LEARNING_MATCH \
    "delivery_key=?1 COLLATE BINARY AND experience_id=?2 AND food_name=?3 COLLATE BINARY " \
    "AND is_rating=?4 AND score=?5 AND occurred_at=?6 AND details=?7 COLLATE BINARY " \
    "AND reward_done=?8 AND addiction_done=?9 AND id=?10 "
#define FOOD_LEARNING_SOURCE \
    "EXISTS(SELECT 1 FROM r2_food_experiences e WHERE e.id=d.experience_id " \
    "AND e.food_name=d.food_name COLLATE NOCASE AND " \
    "(CASE WHEN d.is_rating=1 THEN e.rated_at ELSE e.eaten_at END)=d.occurred_at)"

static int food_learning_bind(sqlite3_stmt *st, const FoodLearningDelivery *d)
{
    int rc = sqlite3_bind_text(st, 1, d->key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, d->experience_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, d->food, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 4, d->is_rating);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 5, d->score);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 6, d->occurred_at);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 7, d->details, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 8, d->reward_done);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 9, d->addiction_done);
    return rc;
}

static int food_learning_matches_locked(const FoodLearningDelivery *d)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT 1 FROM r2_food_learning_delivery d WHERE " FOOD_LEARNING_MATCH
        "AND " FOOD_LEARNING_SOURCE, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = food_learning_bind(st, d);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 10, d->id);
    int valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    return valid;
}

/* Must be called inside the same native transaction as the meal or rating. */
static int food_learning_stage_owned(sqlite3_int64 experience_id, const char *food,
                                     int is_rating, int score, sqlite3_int64 occurred,
                                     const char *details)
{
    if (!reality_db || sqlite3_get_autocommit(reality_db) || experience_id <= 0 ||
        !food || !*food || strlen(food) > REALITY_MAX_TEXT || occurred <= 0 ||
        (is_rating != 0 && is_rating != 1) || score < (is_rating ? 0 : -1) ||
        score > 100 || !details)
        return -1;
    FoodLearningDelivery d = {0};
    d.experience_id = experience_id;
    d.occurred_at = occurred;
    d.is_rating = is_rating;
    d.score = score;
    d.reward_done = is_rating; /* A rating is not a second meal reward. */
    d.details = strdup(details);
    if (!d.details) return -1;
    memcpy(d.food, food, strlen(food) + 1);
    unsigned char bytes[16];
    static const char hex[] = "0123456789abcdef";
    sqlite3_randomness(sizeof(bytes), bytes);
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        d.key[2*i] = hex[bytes[i] >> 4];
        d.key[2*i+1] = hex[bytes[i] & 15];
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_food_learning_delivery(delivery_key,experience_id,food_name,"
        "is_rating,score,occurred_at,details,reward_done,addiction_done) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = food_learning_bind(st, &d);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    if (valid) d.id = sqlite3_last_insert_rowid(reality_db);
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    valid = valid && d.id > 0 && food_learning_matches_locked(&d);
    free(d.details);
    return valid ? 0 : -1;
}

static int food_learning_load_locked(int addiction, sqlite3_int64 after,
                                     FoodLearningDelivery *d)
{
    *d = (FoodLearningDelivery){0};
    if (!reality_ready || !reality_db || !sqlite3_get_autocommit(reality_db)) return -1;
    const char *sql = addiction
        ? "SELECT d.id,d.delivery_key,d.experience_id,d.food_name,d.is_rating,d.score,"
          "d.occurred_at,d.details,d.reward_done,d.addiction_done," FOOD_LEARNING_SOURCE
          " FROM r2_food_learning_delivery d WHERE d.addiction_done=0 AND d.id>? "
          "AND NOT EXISTS(SELECT 1 FROM r2_food_learning_delivery p "
          "WHERE p.food_name=d.food_name COLLATE NOCASE AND p.addiction_done=0 AND p.id<d.id) "
          "ORDER BY d.id LIMIT 1"
        : "SELECT d.id,d.delivery_key,d.experience_id,d.food_name,d.is_rating,d.score,"
          "d.occurred_at,d.details,d.reward_done,d.addiction_done," FOOD_LEARNING_SOURCE
          " FROM r2_food_learning_delivery d WHERE d.reward_done=0 AND d.id>? "
          "ORDER BY d.id LIMIT 1";
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, after);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (rc == SQLITE_ROW) {
        d->id = sqlite3_column_int64(st, 0);
        d->experience_id = sqlite3_column_int64(st, 2);
        d->is_rating = sqlite3_column_int(st, 4);
        d->score = sqlite3_column_int(st, 5);
        d->occurred_at = sqlite3_column_int64(st, 6);
        d->reward_done = sqlite3_column_int(st, 8);
        d->addiction_done = sqlite3_column_int(st, 9);
        int valid = sqlite3_column_type(st, 0) == SQLITE_INTEGER && d->id > after &&
            sqlite3_column_type(st, 2) == SQLITE_INTEGER && d->experience_id > 0 &&
            sqlite3_column_type(st, 4) == SQLITE_INTEGER &&
            (d->is_rating == 0 || d->is_rating == 1) &&
            sqlite3_column_type(st, 5) == SQLITE_INTEGER &&
            d->score >= (d->is_rating ? 0 : -1) && d->score <= 100 &&
            sqlite3_column_type(st, 6) == SQLITE_INTEGER && d->occurred_at > 0 &&
            sqlite3_column_type(st, 8) == SQLITE_INTEGER &&
            (d->reward_done == 0 || d->reward_done == 1) &&
            sqlite3_column_type(st, 9) == SQLITE_INTEGER &&
            (d->addiction_done == 0 || d->addiction_done == 1) &&
            (!d->is_rating || d->reward_done == 1) &&
            (addiction ? !d->addiction_done : !d->reward_done) &&
            sqlite3_column_int(st, 10) == 1 &&
            factual_read_fixed(st, 1, d->key, sizeof(d->key)) == 0 &&
            strlen(d->key) == 32 && strspn(d->key, "0123456789abcdef") == 32 &&
            factual_read_fixed(st, 3, d->food, sizeof(d->food)) == 0 &&
            factual_read_text(st, 7, &d->details, 0) == 0 &&
            sqlite3_step(st) == SQLITE_DONE;
        if (valid) result = 1;
    }
    if (sqlite3_finalize(st) != SQLITE_OK) result = -1;
    return result;
}

static int food_learning_ack_locked(FoodLearningDelivery *d, int addiction)
{
    if (!reality_db || sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK)
        return -1;
    sqlite3_stmt *st = NULL;
    const char *sql = addiction
        ? "UPDATE r2_food_learning_delivery SET addiction_done=1 WHERE " FOOD_LEARNING_MATCH
        : "UPDATE r2_food_learning_delivery SET reward_done=1 WHERE " FOOD_LEARNING_MATCH;
    int rc = sqlite3_prepare_v2(reality_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = food_learning_bind(st, d);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 10, d->id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (addiction) d->addiction_done = 1;
    else d->reward_done = 1;
    return factual_finish_owned(valid && food_learning_matches_locked(d));
}

#undef FOOD_LEARNING_MATCH
#undef FOOD_LEARNING_SOURCE

/* Independent destination lanes. Within Addiction a food's own source
 * commit sequence is strict, including ratings at the same second. A failed
 * food cannot block another food or the separate reward lane. Never hold
 * Reality's owner lock while entering either receiver. */
static void food_learning_replay(void)
{
    pthread_mutex_lock(&food_learning_replay_lock);
    for (int addiction = 0; addiction <= 1; ++addiction) {
        for (int i = 0; i < FACTUAL_REPLAY_BATCH; ++i) {
            FoodLearningDelivery d;
            pthread_mutex_lock(&reality_lock);
            int found = food_learning_load_locked(addiction, food_learning_cursor[addiction], &d);
            pthread_mutex_unlock(&reality_lock);
            if (found != 1) {
                if (found < 0 && d.id > food_learning_cursor[addiction]) {
                    food_learning_cursor[addiction] = d.id;
                    free(d.details);
                    fprintf(stderr, "[R2 Reality] Food learning source row unreadable; retained.\n");
                    continue;
                }
                free(d.details);
                food_learning_cursor[addiction] = 0;
                break;
            }
            food_learning_cursor[addiction] = d.id;
            int delivered = addiction
                ? r2_addiction_deliver_food_once(d.food, d.key, d.score, d.is_rating,
                                                d.details, d.occurred_at)
                : r2_reward_apply_food_once(d.food, d.key, d.occurred_at);
            if (delivered >= 0) {
                pthread_mutex_lock(&reality_lock);
                int ack = food_learning_ack_locked(&d, addiction);
                pthread_mutex_unlock(&reality_lock);
                if (ack != 0)
                    fprintf(stderr, "[R2 Reality] Food learning acknowledgement remains pending.\n");
            } else
                fprintf(stderr, "[R2 Reality] Food learning destination remains pending.\n");
            free(d.details);
        }
    }
    pthread_mutex_unlock(&food_learning_replay_lock);
}

static int reality_eat_internal(const char *food, double fullness, int consume_tracked_item, double energy_override,
                                const char *fridge_ingredients, const char *fridge_taste,
                                int64_t *experience_out)
{
    if (!food || !*food || !r2_reality_is_initialized()) return -1;
    double original_fullness = fullness;
    R2FoodMetric metric = {0};
    if (!fridge_ingredients && load_food_metric(food, &metric) < 0)
        return -1;

    double energy_bonus;
    /* Tracked food always uses its complete configured row. */
    if (consume_tracked_item || !(fullness >= 0.0)) {
        if (metric.fullness < 0.0) {
            fprintf(stderr, "[R2 Reality] No food metric found for '%s' in room/food_metrics.xml.\n", food);
            free(metric.line);
            return -1;
        }
        fullness = metric.fullness;
        energy_bonus = metric.energy;
    } else {
        if (isfinite(fullness) && fullness > 100.0) fullness = 100.0;
        energy_bonus = fullness * 0.1;
    }
    /* A zero-fullness item is not a meal and cannot reset the meal clock. */
    if (energy_override >= 0.0) energy_bonus = energy_override;
    if (!isfinite(fullness) || fullness <= 0.0 || !isfinite(energy_bonus) ||
        (!fridge_ingredients && reality_tick_purchase_locked() != 0)) {
        free(metric.line);
        return -1;
    }
    if (energy_bonus < 0.0) energy_bonus = 0.0;
    if (energy_bonus > 100.0) energy_bonus = 100.0;

    char *container = NULL;
    char *description = NULL;
    int quantity = 0;
    int consumed_tracked_item = 0;
    pthread_mutex_lock(&reality_lock);
    if (sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) {
        pthread_mutex_unlock(&reality_lock);
        free(metric.line);
        return -1;
    }
    if (consume_tracked_item &&
        (read_tracked_item(food, &container, &description, &quantity) != 0 ||
         !container_accessible(container))) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        pthread_mutex_unlock(&reality_lock);
        free(metric.line);
        free(container);
        free(description);
        return -1;
    }

    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "UPDATE r2_reality_self SET hunger=MIN(100,hunger+?), satisfaction=MIN(150,satisfaction+?), seconds_since_meal=0, energy=MIN(100,energy+?), updated_at=CURRENT_TIMESTAMP WHERE id=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 1, fullness);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 2, fullness);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 3, energy_bonus);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
        rc = SQLITE_NOTFOUND;
    if (st) sqlite3_finalize(st);
    st = NULL;

    /* If the food is a tracked world object, consuming it changes the world
       too: one unit disappears, or the remaining quantity is decremented. */
    if (rc == SQLITE_DONE && consume_tracked_item && quantity > 0) {
        if (quantity > 1) {
            if (sqlite3_prepare_v2(reality_db,
                "UPDATE r2_reality_objects SET quantity=quantity-1,updated_at=CURRENT_TIMESTAMP WHERE name=? COLLATE NOCASE",
                -1, &st, NULL) == SQLITE_OK) {
                rc = bind_text(st, 1, food) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
                if (rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1)
                    consumed_tracked_item = 1;
                else if (rc == SQLITE_DONE)
                    rc = SQLITE_NOTFOUND;
            } else rc = SQLITE_ERROR;
        } else {
            if (sqlite3_prepare_v2(reality_db,
                "DELETE FROM r2_reality_objects WHERE name=? COLLATE NOCASE",
                -1, &st, NULL) == SQLITE_OK) {
                rc = bind_text(st, 1, food) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
                if (rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1)
                    consumed_tracked_item = 1;
                else if (rc == SQLITE_DONE)
                    rc = SQLITE_NOTFOUND;
            } else rc = SQLITE_ERROR;
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc == SQLITE_DONE && !write_self_fact_locked(
        "starvation_72h_logged", "no", "Reset by qualifying food intake"))
        rc = SQLITE_CONSTRAINT;
    int64_t experience_id = 0;
    sqlite3_int64 eaten_at = (sqlite3_int64)time(NULL);
    if (rc == SQLITE_DONE && eaten_at <= 0) rc = SQLITE_ERROR;
    if (rc == SQLITE_DONE) {
        st = NULL;
        if (sqlite3_prepare_v2(reality_db,
            "INSERT INTO r2_food_experiences(food_name,ingredients,fullness,energy_bonus,eaten_at,taste) VALUES(?,?,?,?,?,?)",
            -1, &st, NULL) == SQLITE_OK) {
            rc = bind_text(st, 1, food) == 0 ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = bind_text(st, 2, fridge_ingredients ? fridge_ingredients : metric.ingredients) == 0 ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 3, fullness);
            if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 4, energy_bonus);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, eaten_at);
            if (rc == SQLITE_OK) rc = bind_text(st, 6, fridge_taste ? fridge_taste : metric.taste) == 0 ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
        } else rc = SQLITE_ERROR;
        if (rc == SQLITE_DONE) {
            if (sqlite3_changes(reality_db) == 1) experience_id = sqlite3_last_insert_rowid(reality_db);
            else rc = SQLITE_CONSTRAINT;
        }
        if (st) sqlite3_finalize(st);
    }
    if (rc == SQLITE_DONE) {
        int score = -1;
        char *details = NULL;
        if (food_preference_enjoyment_score_locked(food, &score) != 0)
            rc = SQLITE_ERROR;
        else {
            int n = score >= 0
                ? asprintf(&details, "Food=%s; configured fullness=%.1f; learned food enjoyment=%d/100.",
                           food, fullness, score)
                : asprintf(&details, "Food=%s; configured fullness=%.1f; no Reality rating available.",
                           food, fullness);
            if (n < 0 || food_learning_stage_owned(experience_id, food, 0, score,
                                                   eaten_at, details) != 0)
                rc = SQLITE_ERROR;
        }
        free(details);
    }
    free(metric.line);
    char summary[REALITY_MAX_TEXT + 128];
    int length = snprintf(summary, sizeof(summary),
                          "R2 ate %s, a food with a configured %.1f-point fullness value.",
                          food, fullness);
    if (rc == SQLITE_DONE && fridge_ingredients) {
        char transfer_summary[REALITY_MAX_TEXT + 128];
        snprintf(transfer_summary, sizeof(transfer_summary), "R2 ate %s directly from the fridge.", food);
        if (factual_stagef_owned("food_consumed",
                length >= 0 && (size_t)length < sizeof(summary) ? summary : "R2 ate a meal.",
                "Food=%s; modeled fullness and satisfaction credit=%.1f points; "
                "fullness is capped at 100 and satisfaction at 150; tracked object consumed=%s; "
                "food source=%s.", food, fullness, consumed_tracked_item ? "yes" : "no",
                "fridge database") != 0 ||
            factual_stagef_owned("fridge_food_consumed", transfer_summary,
                "Food=%s; source=fridge database; fullness=%.1f; an empty fridge remains empty.",
                food, original_fullness) != 0)
            rc = SQLITE_ERROR;
    }
    if (rc == SQLITE_DONE && fridge_ingredients) {
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "UPDATE r2_inventory_transfer_journal SET phase='committed' "
            "WHERE id=1 AND operation='eat_from_fridge' AND phase='pending' AND item_name=? COLLATE NOCASE",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = bind_text(st, 1, food) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) {
            rc = sqlite3_step(st);
            if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
                rc = SQLITE_NOTFOUND;
        }
        if (sqlite3_finalize(st) != SQLITE_OK && rc == SQLITE_DONE) rc = SQLITE_ERROR;
        if (rc == SQLITE_DONE) {
            st = NULL;
            rc = sqlite3_prepare_v2(reality_db,
                "SELECT 1 FROM r2_inventory_transfer_journal WHERE id=1 "
                "AND operation='eat_from_fridge' AND phase='committed' AND item_name=? COLLATE NOCASE",
                -1, &st, NULL);
            if (rc == SQLITE_OK) rc = bind_text(st, 1, food) == 0 ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = sqlite3_step(st) == SQLITE_ROW ? sqlite3_step(st) : SQLITE_CONSTRAINT;
            if (sqlite3_finalize(st) != SQLITE_OK && rc == SQLITE_DONE) rc = SQLITE_ERROR;
        }
    }
    if (rc == SQLITE_DONE) {
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK)
            (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    } else {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    }
    pthread_mutex_unlock(&reality_lock);
    if (rc == SQLITE_OK && consumed_tracked_item) {
        if (quantity == 1) mirror_remove(food, container);
        else if (mirror_write(food, description, quantity - 1, container) != 0)
            fprintf(stderr, "[R2 Reality] Food state saved, but mirror could not be updated for '%s'.\n", food);
    }
    free(container);
    free(description);
    if (rc != SQLITE_OK) return -1;
    if (experience_out) *experience_out = experience_id;

    if (!fridge_ingredients)
    bridge_eventf("food_consumed",
                  length >= 0 && (size_t)length < sizeof(summary) ? summary : "R2 ate a meal.",
                  1, 0, "Food=%s; modeled fullness and satisfaction credit=%.1f points; "
                  "fullness is capped at 100 and satisfaction at 150; tracked object consumed=%s; "
                  "food source=%s.",
                  food, fullness, consumed_tracked_item ? "yes" : "no",
                  fridge_ingredients ? "fridge database" :
                      consumed_tracked_item ? "tracked inventory" : "configured food metric");
    return 0;
}


int r2_reality_eat(const char *food, double fullness)
{
    return r2_reality_eat_with_experience(food, fullness, NULL);
}

int r2_reality_eat_with_experience(const char *food, double fullness, int64_t *experience_out)
{
    if (experience_out) *experience_out = 0;
    if (experience_out) *experience_out = 0;
    pthread_mutex_lock(&purchase_lock);
    int rc = inventory_prepare_mutation();
    if (rc == 0) rc = reality_eat_internal(food, fullness, 1, -1.0, NULL, NULL, experience_out);
    if (rc == 0) food_learning_replay();
    pthread_mutex_unlock(&purchase_lock);
    return rc;
}

/* When listing candidates, preserve each whole authoritative name. With no
 * output stream this is an existence check and can stop on the first match. */
static int autonomous_food_candidates(FILE *out)
{
    int available = 0;
    pthread_mutex_lock(&reality_lock);
    sqlite3_stmt *st = NULL;
    int rc = reality_ready && reality_db ? sqlite3_prepare_v2(reality_db,
        "SELECT name,container FROM r2_reality_objects WHERE quantity>0 ORDER BY id",
        -1, &st, NULL) : SQLITE_MISUSE;
    if (rc == SQLITE_OK) {
        int step;
        while ((step = sqlite3_step(st)) == SQLITE_ROW) {
            const char *name = (const char *)sqlite3_column_text(st, 0);
            const char *container = (const char *)sqlite3_column_text(st, 1);
            if (!name || !container || strlen(name) != (size_t)sqlite3_column_bytes(st, 0) ||
                strlen(container) != (size_t)sqlite3_column_bytes(st, 1)) {
                rc = SQLITE_CORRUPT;
                break;
            }
            if (!container_accessible(container)) continue;
            R2FoodMetric metric;
            int metric_state = load_food_metric(name, &metric);
            double fullness = metric.fullness;
            free(metric.line);
            if (metric_state < 0) {
                rc = SQLITE_IOERR;
                break;
            }
            if (metric_state > 0 && isfinite(fullness) && fullness > 0.0) {
                available = 1;
                if (!out) break;
                if (fprintf(out, "Tracked food: %s (fullness %.1f)\n", name, fullness) < 0) {
                    rc = SQLITE_IOERR;
                    break;
                }
            }
        }
        if (rc == SQLITE_OK && step != SQLITE_DONE && (out || !available)) rc = step;
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&reality_lock);
    if (rc != SQLITE_OK) return -1;
    if ((!out && available) || !reality_is_home()) return available;

    pthread_mutex_lock(&fridge_lock);
    st = NULL;
    rc = fridge_db ? sqlite3_prepare_v2(fridge_db,
        "SELECT name,fullness FROM r2_fridge_items WHERE quantity>0 AND fullness>0 ORDER BY name",
        -1, &st, NULL) : SQLITE_MISUSE;
    if (rc == SQLITE_OK) {
        int step;
        while ((step = sqlite3_step(st)) == SQLITE_ROW) {
            const char *name = (const char *)sqlite3_column_text(st, 0);
            double fullness = sqlite3_column_double(st, 1);
            if (!name || strlen(name) != (size_t)sqlite3_column_bytes(st, 0) || !isfinite(fullness)) {
                rc = SQLITE_CORRUPT;
                break;
            }
            available = 1;
            if (!out) break;
            if (fprintf(out, "Fridge food: %s (fullness %.1f)\n", name, fullness) < 0) {
                rc = SQLITE_IOERR;
                break;
            }
        }
        if (rc == SQLITE_OK && step != SQLITE_DONE && (out || !available)) rc = step;
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&fridge_lock);
    return rc == SQLITE_OK ? available : -1;
}

int r2_reality_autonomous_food_available(void)
{
    return autonomous_food_candidates(NULL);
}

char *r2_reality_autonomous_food_context(void)
{
    char *context = NULL;
    size_t length = 0;
    FILE *out = open_memstream(&context, &length);
    if (!out) return NULL;
    int available = autonomous_food_candidates(out);
    if (available == 0 && fputs("No accessible metric-backed food is listed.\n", out) < 0)
        available = -1;
    if (fclose(out) != 0 || available < 0) {
        free(context);
        return NULL;
    }
    return context;
}

char *r2_reality_food_context(const char *food)
{
    return r2_reality_food_experience_context(food, 0);
}

char *r2_reality_food_experience_context(const char *food, int64_t experience_id)
{
    if (!food || !*food || experience_id < 0 || !r2_reality_is_initialized()) return NULL;
    R2FoodMetric metric = {0};
    char *ingredients = NULL, *taste = NULL;
    if (experience_id) {
        pthread_mutex_lock(&reality_lock);
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(reality_db,
            "SELECT ingredients,taste,fullness,energy_bonus FROM r2_food_experiences "
            "WHERE id=? AND food_name=? COLLATE NOCASE AND satisfaction IS NULL;", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, experience_id);
        if (rc == SQLITE_OK && bind_text(st, 2, food) != 0) rc = SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            metric.fullness = sqlite3_column_double(st, 2);
            metric.energy = sqlite3_column_double(st, 3);
            rc = inventory_read_text(st, 0, &ingredients);
            if (rc == SQLITE_OK) rc = inventory_read_text(st, 1, &taste);
        }
        sqlite3_finalize(st);
        pthread_mutex_unlock(&reality_lock);
        if (rc != SQLITE_OK || !isfinite(metric.fullness) || !isfinite(metric.energy)) {
            free(ingredients);
            free(taste);
            return NULL;
        }
        metric.ingredients = ingredients;
        metric.taste = taste;
    } else if (load_food_metric(food, &metric) < 0) return NULL;
    char fullness_text[64] = {0};
    if (metric.fullness < 0) snprintf(fullness_text, sizeof(fullness_text), "not configured");
    else snprintf(fullness_text, sizeof(fullness_text), "%.1f/100", metric.fullness);
    char *preferences = query_text(
        "SELECT ingredient,printf('average enjoyment rating %.2f/2',satisfaction_sum/rating_count),printf('%d ratings',rating_count) FROM r2_food_ingredient_preferences WHERE rating_count>0 ORDER BY satisfaction_sum*1.0/rating_count DESC", NULL);
    char *history = query_text(
        "SELECT food_name,printf('enjoyment rating %+d/2',satisfaction),notes FROM r2_food_experiences WHERE food_name=? COLLATE NOCASE AND satisfaction IS NOT NULL ORDER BY eaten_at DESC LIMIT 10", food);
    char *food_pref = query_text(
        "SELECT food_name,printf('average enjoyment rating %.2f/2',satisfaction_sum/rating_count),printf('%d ratings',rating_count) FROM r2_food_preferences WHERE food_name=? COLLATE NOCASE AND rating_count>0", food);
    if (!preferences || !history || !food_pref) {
        free(preferences); free(history); free(food_pref);
        free(metric.line); free(ingredients); free(taste);
        return NULL;
    }
    char *out = NULL;
    if (asprintf(&out,
        "FOOD EXPERIENCE CONTEXT (learned subjective preferences; not hard-coded):\n"
        "Food: %s\nConfigured fullness: %s\nConfigured energy bonus: %.1f\nIngredients: %s\nSensory description: %s\n"
        "Past experiences with this food:\n%sFood preference summary:\n%sIngredient preference summaries:\n%s"
        "Food enjoyment is a subjective modeled rating from -2 (strong dislike) to +2 (strong enjoyment); 0 means neutral/uncertain. "
        "Fullness and satisfaction are independent. Ingredient summaries are learned only from rated eating experiences.",
        food, fullness_text, metric.energy,
        *metric.ingredients ? metric.ingredients : "not specified",
        *metric.taste ? metric.taste : "not specified",
        history, food_pref, preferences) < 0)
        out = NULL;
    free(preferences); free(history); free(food_pref);
    free(metric.line);
    free(ingredients);
    free(taste);
    return out;
}

int r2_reality_rate_food(const char *food, int satisfaction, const char *notes)
{
    return r2_reality_rate_food_experience(food, 0, satisfaction, notes);
}

int r2_reality_rate_food_experience(const char *food, int64_t requested_id,
                                   int satisfaction, const char *notes)
{
    if (!food || !*food || requested_id < 0 || satisfaction < -2 || satisfaction > 2 ||
        !r2_reality_is_initialized()) return -1;

    char *ingredient_copy = NULL;
    char *rated_ingredients = NULL;
    char *rated_taste = NULL;

    /*
     * One rating updates the experience and both levels of learned preference.
     * These writes must commit or roll back together: returning an error after
     * only part of the learning has been stored would corrupt future averages.
     */
    pthread_mutex_lock(&reality_lock);
    int rc = sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    sqlite3_stmt *st = NULL;
    sqlite3_int64 experience_id = 0;
    sqlite3_int64 rated_at = (sqlite3_int64)time(NULL);
    if (rc == SQLITE_OK && rated_at <= 0) rc = SQLITE_ERROR;

    if (rc == SQLITE_OK)
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT id,ingredients,taste FROM r2_food_experiences "
            "WHERE food_name=?1 COLLATE NOCASE AND satisfaction IS NULL AND (?2=0 OR id=?2) "
            "ORDER BY eaten_at DESC,id DESC LIMIT 1",
            -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = bind_text(st, 1, food);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, requested_id);
    if (rc == SQLITE_OK) {
        int step_rc = sqlite3_step(st);
        if (step_rc == SQLITE_ROW) {
            experience_id = sqlite3_column_int64(st, 0);
            if (sqlite3_column_type(st, 1) == SQLITE_NULL && !requested_id) {
                R2FoodMetric metric;
                if (load_food_metric(food, &metric) < 0) rc = SQLITE_IOERR;
                else ingredient_copy = strdup(metric.ingredients);
                free(metric.line);
            } else {
                rc = inventory_read_text(st, 1, &ingredient_copy);
            }
            if (rc == SQLITE_OK) rc = inventory_read_text(st, 2, &rated_taste);
            if (rc == SQLITE_OK) {
                if (ingredient_copy) rated_ingredients = strdup(ingredient_copy);
                if (!rated_ingredients) rc = SQLITE_NOMEM;
            }
        } else if (step_rc == SQLITE_DONE) {
            rc = SQLITE_NOTFOUND;
        } else {
            rc = step_rc;
        }
    }
    if (st) { sqlite3_finalize(st); st = NULL; }
    if (rc == SQLITE_OK && experience_id == 0) rc = SQLITE_NOTFOUND;


    if (rc == SQLITE_OK)
        rc = sqlite3_prepare_v2(reality_db,
            "UPDATE r2_food_experiences SET satisfaction=?,notes=?,rated_at=? WHERE id=? AND satisfaction IS NULL",
            -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int(st, 1, satisfaction);
    if (rc == SQLITE_OK)
        rc = bind_text(st, 2, notes ? notes : "");
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 3, rated_at);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 4, experience_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
            rc = SQLITE_NOTFOUND;
    }
    if (st) { sqlite3_finalize(st); st = NULL; }

    if (rc == SQLITE_DONE)
        rc = sqlite3_prepare_v2(reality_db,
            "INSERT INTO r2_food_preferences(food_name,satisfaction_sum,rating_count,updated_at) VALUES(?,?,1,?) ON CONFLICT(food_name) DO UPDATE SET satisfaction_sum=satisfaction_sum+excluded.satisfaction_sum,rating_count=rating_count+1,updated_at=excluded.updated_at",
            -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = bind_text(st, 1, food);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_double(st, 2, (double)satisfaction);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 3, rated_at);
    if (rc == SQLITE_OK)
        rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
        rc = SQLITE_CONSTRAINT;
    if (st) { sqlite3_finalize(st); st = NULL; }

    if (rc == SQLITE_DONE) {
        char *save = NULL;
        for (char *part = strtok_r(ingredient_copy, ",", &save);
             part && rc == SQLITE_DONE;
             part = strtok_r(NULL, ",", &save)) {
            while (isspace((unsigned char)*part)) part++;
            size_t len = strlen(part);
            while (len && isspace((unsigned char)part[len - 1]))
                part[--len] = '\0';
            if (!*part) continue;

            rc = sqlite3_prepare_v2(reality_db,
                "INSERT INTO r2_food_ingredient_preferences(ingredient,satisfaction_sum,rating_count,updated_at) VALUES(?,?,1,?) ON CONFLICT(ingredient) DO UPDATE SET satisfaction_sum=satisfaction_sum+excluded.satisfaction_sum,rating_count=rating_count+1,updated_at=excluded.updated_at",
                -1, &st, NULL);
            if (rc == SQLITE_OK)
                rc = bind_text(st, 1, part);
            if (rc == SQLITE_OK)
                rc = sqlite3_bind_double(st, 2, (double)satisfaction);
            if (rc == SQLITE_OK)
                rc = sqlite3_bind_int64(st, 3, rated_at);
            if (rc == SQLITE_OK)
                rc = sqlite3_step(st);
            if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
                rc = SQLITE_CONSTRAINT;
            if (st) { sqlite3_finalize(st); st = NULL; }
        }
    }

    if (rc == SQLITE_DONE) {
        int score = -1;
        if (food_preference_enjoyment_score_locked(food, &score) != 0 || score < 0 ||
            food_learning_stage_owned(experience_id, food, 1, score, rated_at,
                                      notes ? notes : "") != 0)
            rc = SQLITE_ERROR;
    }
    if (rc == SQLITE_DONE) {
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK)
            (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    } else {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    }
    char error_message[256] = {0};
    if (rc != SQLITE_OK)
        snprintf(error_message, sizeof(error_message), "%s", sqlite3_errmsg(reality_db));
    pthread_mutex_unlock(&reality_lock);
    free(ingredient_copy);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Reality] Food rating transaction failed: %s\n",
                error_message[0] ? error_message : "unknown SQLite error");
        free(rated_ingredients);
        free(rated_taste);
        return -1;
    }

    char *details = NULL;
    if (asprintf(&details, "Food=%s; ingredients=%s; sensory description=%s; "
                "enjoyment_rating=%d/2; reason=%s. This is a learned subjective simulation.",
                food, *rated_ingredients ? rated_ingredients : "not specified",
                *rated_taste ? rated_taste : "not specified", satisfaction,
                notes ? notes : "not supplied") < 0)
        details = NULL;
    bridge_event("food_preference_learned", "R2 recorded a modeled enjoyment rating.",
                 details, 1, 0);
    free(details);
    free(rated_ingredients);
    free(rated_taste);
    food_learning_replay();
    return 0;
}

/* Return exact finite numeric state for the restorative sleep transition. */
static int read_sleep_state_locked(double *sleepiness, double *energy)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT sleepiness,energy FROM r2_reality_self WHERE id=1", -1, &st, NULL);
    int valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW;
    double values[2] = {0};
    for (int i = 0; valid && i < 2; ++i) {
        int type = sqlite3_column_type(st, i);
        values[i] = sqlite3_column_double(st, i);
        valid = (type == SQLITE_INTEGER || type == SQLITE_FLOAT) &&
            isfinite(values[i]) && values[i] >= 0.0 && values[i] <= 100.0;
    }
    if (valid) valid = sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (!valid) return -1;
    *sleepiness = values[0];
    *energy = values[1];
    return 0;
}

int r2_reality_sleep(double hours)
{
    if (!isfinite(hours) || hours <= 0.0 || hours > 48.0) return -1;
    pthread_mutex_lock(&purchase_lock);
    if (reality_tick_purchase_locked() != 0) {
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
    pthread_mutex_lock(&reality_lock);
    if (!reality_begin_write_locked()) {
        pthread_mutex_unlock(&reality_lock);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
    double sleepiness = 0.0, energy = 0.0;
    int valid = update_hunger_locked(hours * 3600.0) == 0 &&
        read_sleep_state_locked(&sleepiness, &energy) == 0;
    double expected_sleepiness = fmax(0.0, sleepiness - hours * 12.5);
    double expected_energy = fmin(100.0, energy + hours * 10.0);
    sqlite3_stmt *st = NULL;
    int rc = valid ? sqlite3_prepare_v2(reality_db,
        "UPDATE r2_reality_self SET sleepiness=?, energy=?, updated_at=CURRENT_TIMESTAMP WHERE id=1",
        -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 1, expected_sleepiness);
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 2, expected_energy);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    valid = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    if (valid)
        valid = read_sleep_state_locked(&sleepiness, &energy) == 0 &&
            sleepiness == expected_sleepiness && energy == expected_energy;
    int result = reality_finish_write_locked(valid);
    pthread_mutex_unlock(&reality_lock);
    pthread_mutex_unlock(&purchase_lock);
    if (result != 0) return -1;
    char summary[512], details[1024];
    snprintf(summary, sizeof(summary), "R2 slept for %.2f modeled hours.", hours);
    snprintf(details, sizeof(details), "Sleep duration=%.2f hours; sleepiness reduced by %.2f points and energy restored by %.2f points, capped at 100.", hours, hours*12.5, hours*10.0);
    bridge_event("sleep_completed", summary, details, 1, 1);
    return 0;
}

int r2_reality_record_dream(const char *description)
{
    if (!description || !*description || strlen(description) > REALITY_MAX_TEXT) return -1;
    int rc = r2_reality_set_self("last_reported_dream", description,
        "A dream description explicitly reported or authored by R2; not independently verified.");
    if (rc == 0) {
        bridge_event("dream_reported", "R2 recorded a private simulated dream.",
                     description, 0, 0);
        size_t n = strlen(description) + 128;
        char *entry = malloc(n);
        if (entry) {
            snprintf(entry, n, "Private simulated dream report (not a waking event):\n%s", description);
            if (r2_diary_active()) r2_diary_write(entry);
            free(entry);
        }
    }
    return rc;
}

char *r2_reality_money_context(void)
{
    if (!r2_reality_is_initialized()) return NULL;
    sqlite3_int64 cash=0,bank=0;
    /* Read the account only after recovering interrupted cross-file changes.
       Otherwise context construction can expose a half-applied transfer as
       current reality, even though the next operation will roll it back. */
    pthread_mutex_lock(&purchase_lock);
    pthread_mutex_lock(&reality_lock);
    int rc = purchase_journal_recover();
    if (rc == 0) rc = money_journal_recover(NULL);
    if (rc == 0) rc = money_read_locked(&cash,&bank);
    int at_home = reality_is_home();
    pthread_mutex_unlock(&reality_lock);
    if (rc != 0) {
        pthread_mutex_unlock(&purchase_lock);
        return NULL;
    }
    money_mirror_write(cash,bank);
    pthread_mutex_unlock(&purchase_lock);
    char out[768];
    snprintf(out,sizeof(out),
        "MONEY ACCOUNT (derived from physical files): carried cash=$%.2f; piggybank=$%.2f; total=$%.2f. %s Each money/money(N) file is $1; change.txt stores cents. Deleting a bill removes that dollar permanently; no restart refill occurs.",
        cash/100.0,bank/100.0,(cash+bank)/100.0,
        at_home ? "Wallet and piggybank are accessible at home." :
                            "Away from home: only carried cash is spendable; piggybank is inaccessible.");
    return strdup(out);
}
static int money_transfer(double amount, int deposit)
{
    if (!r2_reality_is_initialized() || !isfinite(amount) ||
        amount <= 0.0 || amount > 1000000.0) return -1;
    sqlite3_int64 cents = (sqlite3_int64)llround(amount * 100.0);
    if (cents <= 0 || fabs(amount * 100.0 - (double)cents) > 0.0001) return -1;

    char wallet[1200], piggybank[1200];
    money_dir_path(0, wallet, sizeof(wallet));
    money_dir_path(1, piggybank, sizeof(piggybank));
    pthread_mutex_lock(&purchase_lock);
    pthread_mutex_lock(&reality_lock);
    if (!reality_is_home()) {
        pthread_mutex_unlock(&reality_lock);
        pthread_mutex_unlock(&purchase_lock);
        return -1; /* The piggybank does not travel with R2. */
    }

    sqlite3_int64 cash = 0, bank = 0;
    sqlite3_int64 old_cash = 0, old_bank = 0;
    int rc = purchase_journal_recover();
    if (rc == 0) rc = money_journal_recover(NULL);
    if (rc == 0) rc = money_read_locked(&cash, &bank);
    old_cash = cash;
    old_bank = bank;
    if (rc == 0 && ((deposit && cash < cents) || (!deposit && bank < cents)))
        rc = -1;

    sqlite3_int64 new_cash = cash, new_bank = bank;
    if (rc == 0) {
        new_cash = deposit ? cash - cents : cash + cents;
        new_bank = deposit ? bank + cents : bank - cents;
        if (new_cash < 0 || new_bank < 0 ||
            new_cash > 100000000LL || new_bank > 100000000LL) rc = -1;
    }

    int journal_started = 0;
    if (rc == 0) {
        rc = money_journal_begin(old_cash, old_bank, new_cash, new_bank,
                                 deposit ? "deposit" : "withdrawal");
        journal_started = rc == 0;
    }
    if (rc == 0 && money_set_dir_balance(wallet, new_cash, NULL) != 0) rc = -1;
#ifdef R2_MONEY_TEST_FAILURE_INJECTION
    if (rc == 0 && getenv("R2_TEST_MONEY_TRANSFER_FAIL_AFTER_WALLET")) rc = -1;
#endif
    if (rc == 0 && money_set_dir_balance(piggybank, new_bank, NULL) != 0) rc = -1;
    if (rc == 0 && money_read_locked(&cash, &bank) != 0) rc = -1;

    if (rc == 0) {
        if (money_journal_mark_committed(old_cash, old_bank, new_cash, new_bank,
                                         deposit ? "deposit" : "withdrawal") == 0) {
            /* A committed journal is safe to leave behind; startup can clean it. */
            (void)money_journal_clear();
        } else {
            int was_committed = 0;
            if (money_journal_recover(&was_committed) != 0 || !was_committed) rc = -1;
            else rc = 0; /* The durable commit marker won despite an ambiguous return. */
        }
    } else if (journal_started) {
        int was_committed = 0;
        if (money_journal_recover(&was_committed) != 0) {
            fprintf(stderr, "[R2 Money] CRITICAL: transfer rollback is pending; durable journal retained for startup recovery.\n");
        } else if (was_committed) {
            rc = 0;
        }
    }

    if (money_read_locked(&cash, &bank) != 0) {
        if (rc == 0) rc = -1;
        fprintf(stderr, "[R2 Money] Could not refresh derived account summary after transfer.\n");
    }
    pthread_mutex_unlock(&reality_lock);
    if (rc == 0 || journal_started) money_mirror_write(cash, bank);
    pthread_mutex_unlock(&purchase_lock);
    return rc == 0 ? 0 : -1;
}

int r2_reality_money_receive(double amount)
{
    if (!r2_reality_is_initialized() || !isfinite(amount) ||
        amount <= 0.0 || amount > 1000000.0) return -1;
    sqlite3_int64 cents = (sqlite3_int64)llround(amount * 100.0);
    if (cents <= 0 || fabs(amount * 100.0 - (double)cents) > 0.0001) return -1;

    char wallet[1200];
    money_dir_path(0, wallet, sizeof(wallet));
    pthread_mutex_lock(&purchase_lock);
    pthread_mutex_lock(&reality_lock);
    sqlite3_int64 cash = 0, bank = 0;
    int rc = purchase_journal_recover();
    /* A previous interrupted deposit/withdrawal must be resolved before a
       new receipt changes the authoritative wallet files. Otherwise a later
       recovery could restore the old balance and erase this receipt. */
    if (rc == 0) rc = money_journal_recover(NULL);
    if (rc == 0) rc = money_recover_transactions(wallet);
    if (rc == 0) rc = money_read_locked(&cash, &bank);
    sqlite3_int64 old_cash = cash, old_bank = bank;
    int journal_started = 0, settled = 0;
    if (rc == 0 && cash <= 100000000LL - cents) {
        /* Keep the original balance outside the directory transaction. A
           renamed-but-unsynced inner marker may win even when its writer
           reports failure; the pending outer intent still owns rollback. */
        rc = money_journal_begin(old_cash, old_bank, old_cash + cents,
                                 old_bank, "receipt");
        journal_started = rc == 0;
    } else rc = -1;
    if (rc == 0 && money_set_dir_balance(wallet, old_cash + cents, NULL) != 0)
        rc = -1;
#ifdef R2_MONEY_TEST_FAILURE_INJECTION
    if (rc == 0 && getenv("R2_TEST_MONEY_RECEIPT_INTERRUPT_AFTER_WALLET")) {
        pthread_mutex_unlock(&reality_lock);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#endif
    if (rc == 0 && (money_read_locked(&cash, &bank) != 0 ||
                    cash != old_cash + cents || bank != old_bank))
        rc = -1;
    if (rc == 0 && money_journal_mark_committed(old_cash, old_bank, old_cash + cents, old_bank, "receipt") == 0) {
        settled = 1;
        (void)money_journal_clear(); /* Committed cleanup is independent. */
    } else if (journal_started) {
        int was_committed = 0;
        int recovered = money_journal_recover(&was_committed);
        if (was_committed) {
            /* A durable outer commit won; never invite a duplicate receipt
               merely because cleanup or a derived summary refresh failed. */
            rc = 0;
        } else rc = -1;
        if (recovered == 0 && money_read_locked(&cash, &bank) == 0)
            settled = 1;
        if (recovered != 0)
            fprintf(stderr, "[R2 Money] Cash receipt settlement remains journaled; further money operations must reconcile it.\n");
    }
    pthread_mutex_unlock(&reality_lock);
    if (settled) money_mirror_write(cash, bank);
    pthread_mutex_unlock(&purchase_lock);
    return rc == 0 ? 0 : -1;
}
int r2_reality_money_deposit(double amount){return money_transfer(amount,1);}
int r2_reality_money_withdraw(double amount){return money_transfer(amount,0);}
static int purchase_inventory_state(const char *name, const char *destination,
                                   sqlite3_int64 *quantity, char *container, size_t cap)
{
    if (quantity) *quantity = 0;
    if (container && cap) container[0] = '\0';
    if (!name || !destination) return -1;
    sqlite3 *db = !strcasecmp(destination, "fridge") ? fridge_db : reality_db;
    if (!db) return -1;
    /* Callers hold reality_lock while inspecting the purchase journal.
       Fridge has its own database/lock; the Reality DB must not be relocked. */
    int is_fridge = !strcasecmp(destination, "fridge");
    if (is_fridge) pthread_mutex_lock(&fridge_lock);
    sqlite3_stmt *st = NULL;
    int rc;
    if (!strcasecmp(destination, "fridge")) {
        rc = sqlite3_prepare_v2(db,
            "SELECT quantity FROM r2_fridge_items WHERE name=? COLLATE NOCASE",
            -1, &st, NULL);
    } else {
        rc = sqlite3_prepare_v2(db,
            "SELECT quantity,container FROM r2_reality_objects WHERE name=? COLLATE NOCASE",
            -1, &st, NULL);
    }
    if (rc == SQLITE_OK) {
        bind_text(st, 1, name);
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            if (quantity) *quantity = sqlite3_column_int64(st, 0);
            if (container && cap) {
                const unsigned char *c = !strcasecmp(destination, "fridge")
                    ? (const unsigned char *)"fridge" : sqlite3_column_text(st, 1);
                snprintf(container, cap, "%s", c ? (const char *)c : "");
            }
            rc = SQLITE_DONE;
        } else if (rc == SQLITE_DONE) {
            if (quantity) *quantity = 0;
            if (container && cap) container[0] = '\0';
        }
    }
    if (st) sqlite3_finalize(st);
    if (is_fridge) pthread_mutex_unlock(&fridge_lock);
    return rc == SQLITE_DONE ? 0 : -1;
}

static int purchase_journal_begin(sqlite3_int64 old_cash, sqlite3_int64 old_bank,
                                  sqlite3_int64 new_cash, sqlite3_int64 new_bank,
                                  const char *name, const char *description,
                                  const char *destination, sqlite3_int64 pre_quantity,
                                  const char *pre_container)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return -1;
    int rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_purchase_journal(id,old_cash_cents,old_bank_cents,new_cash_cents,new_bank_cents,item_name,item_description,destination,pre_quantity,pre_container,phase) "
        "VALUES(1,?,?,?,?,?,?,?,?,?,'pending')",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, old_cash);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, old_bank);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, new_cash);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 4, new_bank);
    if (rc == SQLITE_OK && bind_text(st, 5, name) != 0) rc = SQLITE_ERROR;
    if (rc == SQLITE_OK && bind_text(st, 6, description) != 0) rc = SQLITE_ERROR;
    if (rc == SQLITE_OK && bind_text(st, 7, destination) != 0) rc = SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 8, pre_quantity);
    if (rc == SQLITE_OK && bind_text(st, 9, pre_container) != 0) rc = SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (st) sqlite3_finalize(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1)
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    else if (rc == SQLITE_DONE)
        rc = SQLITE_CONSTRAINT;
    if (rc != SQLITE_OK) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    return 0;
}

static int purchase_journal_set_phase(const char *phase)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return -1;
    int rc = sqlite3_prepare_v2(reality_db,
        "UPDATE r2_purchase_journal SET phase=? WHERE id=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK && bind_text(st, 1, phase) != 0) rc = SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (st) sqlite3_finalize(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1)
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    else rc = SQLITE_ERROR;
    if (rc != SQLITE_OK) {
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    return 0;
}

static int purchase_journal_clear(void)
{
    int rc = sqlite3_exec(reality_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) return -1;
    rc = sqlite3_exec(reality_db, "DELETE FROM r2_purchase_journal WHERE id=1",
                      NULL, NULL, NULL);
    if (rc == SQLITE_OK && sqlite3_changes(reality_db) == 1)
        rc = sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL);
    else if (rc == SQLITE_OK)
        rc = SQLITE_CONSTRAINT;
    if (rc != SQLITE_OK) (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    return rc == SQLITE_OK ? 0 : -1;
}

/* A pending purchase is committed only when the intended inventory stack
   visibly advanced in the intended container. Otherwise recovery refunds it. */
static int purchase_journal_recover(void)
{
    sqlite3_stmt *st = NULL;
    sqlite3_int64 old_cash=0, old_bank=0, new_cash=0, new_bank=0, pre_quantity=0;
    char name[REALITY_MAX_TEXT+1]={0}, destination[REALITY_MAX_TEXT+1]={0};
    char pre_container[REALITY_MAX_TEXT+1]={0}, phase[24]={0};
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT old_cash_cents,old_bank_cents,new_cash_cents,new_bank_cents,item_name,destination,pre_quantity,pre_container,phase "
        "FROM r2_purchase_journal WHERE id=1", -1, &st, NULL);
    if (rc != SQLITE_OK) return -1;
    rc = sqlite3_step(st);
    if (rc == SQLITE_DONE) { sqlite3_finalize(st); return 0; }
    if (rc != SQLITE_ROW) { sqlite3_finalize(st); return -1; }
    old_cash=sqlite3_column_int64(st,0); old_bank=sqlite3_column_int64(st,1);
    new_cash=sqlite3_column_int64(st,2); new_bank=sqlite3_column_int64(st,3);
    snprintf(name,sizeof(name),"%s",sqlite3_column_text(st,4) ? (const char *)sqlite3_column_text(st,4) : "");
    snprintf(destination,sizeof(destination),"%s",sqlite3_column_text(st,5) ? (const char *)sqlite3_column_text(st,5) : "");
    pre_quantity=sqlite3_column_int64(st,6);
    snprintf(pre_container,sizeof(pre_container),"%s",sqlite3_column_text(st,7) ? (const char *)sqlite3_column_text(st,7) : "");
    snprintf(phase,sizeof(phase),"%s",sqlite3_column_text(st,8) ? (const char *)sqlite3_column_text(st,8) : "");
    sqlite3_finalize(st);

    sqlite3_int64 current_quantity=0;
    char current_container[REALITY_MAX_TEXT+1]={0};
    if (purchase_inventory_state(name,destination,&current_quantity,current_container,sizeof(current_container)) != 0)
        return -1;
    int delivered = current_quantity > pre_quantity &&
        !strcasecmp(current_container,destination);
    int keep_charge = delivered || !strcmp(phase,"committed");
    if (!keep_charge && strcmp(phase,"pending")) return -1;

    char wallet[1200], piggybank[1200];
    money_dir_path(0,wallet,sizeof(wallet));
    money_dir_path(1,piggybank,sizeof(piggybank));
    /* An unchanged bank balance is not part of this purchase's charge.
       Recover any legacy interrupted directory transaction, but do not
       replace untouched piggybank money as part of a wallet-only purchase. */
    if (money_set_dir_balance(wallet,keep_charge ? new_cash : old_cash,NULL) != 0 ||
        (old_bank != new_bank ?
            money_set_dir_balance(piggybank,keep_charge ? new_bank : old_bank,NULL) :
            money_recover_transactions(piggybank)) != 0 ||
        money_read_locked(NULL,NULL) != 0) {
        fprintf(stderr,"[R2 Money] Purchase recovery could not reconcile physical balances; journal retained.\\n");
        return -1;
    }
    if (purchase_journal_clear() != 0) return -1;
    money_mirror_write(keep_charge ? new_cash : old_cash,keep_charge ? new_bank : old_bank);
    return 0;
}

int r2_reality_buy_item(const char *name, const char *description,
                       double price, const char *container)
{
    if (!name || !*name || strlen(name)>REALITY_MAX_TEXT ||
        (description && strlen(description)>REALITY_MAX_TEXT) ||
        !isfinite(price) || price <= 0.0 || price > 1000000.0 ||
        !r2_reality_is_initialized()) return -1;
    sqlite3_int64 cents = (sqlite3_int64)llround(price * 100.0);
    if (cents <= 0 || fabs(price * 100.0 - (double)cents) > 0.0001) return -1;

    char destination_buf[REALITY_MAX_TEXT+1];
    canonical_container_name(container && *container ? container : "pockets",
                             destination_buf,sizeof(destination_buf));
    const char *destination = destination_buf;
    if (!container_accessible(destination)) return -1;
    if (!strcasecmp(destination,"fridge")) {
        double fullness=0.0, energy=0.0;
        if (!reality_is_home() || food_metric(name,&fullness,&energy)!=0) return -1;
    }

    char wallet[1200], piggybank[1200];
    money_dir_path(0,wallet,sizeof(wallet));
    money_dir_path(1,piggybank,sizeof(piggybank));
    pthread_mutex_lock(&purchase_lock);
    pthread_mutex_lock(&reality_lock);
    if (!container_accessible(destination) ||
        inventory_transfer_recover_locked()!=0 ||
        purchase_journal_recover()!=0 || money_journal_recover(NULL)!=0) {
        pthread_mutex_unlock(&reality_lock);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
    sqlite3_int64 pre_quantity=0;
    char pre_container[REALITY_MAX_TEXT+1]={0};
    if (purchase_inventory_state(name,destination,&pre_quantity,pre_container,sizeof(pre_container))!=0) {
        pthread_mutex_unlock(&reality_lock);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
    sqlite3_int64 cash=0, bank=0;
    int rc=money_read_locked(&cash,&bank);
    sqlite3_int64 old_cash=cash, old_bank=bank;
    /* The bank balance may be known to the host accounting system, but
       only carried cash is spendable while R2 is away from home. */
    if (rc==0 && (reality_is_home() ? cash+bank : cash)<cents) rc=-1;
    sqlite3_int64 new_cash=cash, new_bank=bank;
    if (rc==0) {
        sqlite3_int64 spend_cash=cash<cents?cash:cents;
        new_cash=cash-spend_cash;
        new_bank=bank-(cents-spend_cash);
        if (new_cash<0 || new_bank<0) rc=-1;
    }
    if (rc==0)
        rc=purchase_journal_begin(old_cash,old_bank,new_cash,new_bank,name,
            description ? description : "Purchased item",destination,pre_quantity,pre_container);
    if (rc==0 && (money_set_dir_balance(wallet,new_cash,NULL)!=0 ||
                  (new_bank != old_bank && money_set_dir_balance(piggybank,new_bank,NULL)!=0) ||
                  money_read_locked(&cash,&bank)!=0)) rc=-1;
    if (rc!=0) {
        /* If an intent was persisted, recovery owns rollback; never erase it
           unless restoring the original balances succeeded. */
        if (purchase_journal_recover()!=0)
            fprintf(stderr,"[R2 Money] Purchase failed and recovery remains pending; journal retained.\\n");
        pthread_mutex_unlock(&reality_lock);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#ifdef R2_MONEY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_PURCHASE_INTERRUPT_BEFORE_ITEM")) {
        /* Leave durable intent and deducted money exactly as a crash would. */
        pthread_mutex_unlock(&reality_lock);
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#endif
    pthread_mutex_unlock(&reality_lock);

    if (reality_add_item_internal(name,description ? description : "Purchased item",destination,1,0)!=0) {
        pthread_mutex_lock(&reality_lock);
        int recovery_rc=purchase_journal_recover();
        pthread_mutex_unlock(&reality_lock);
        if (recovery_rc!=0)
            fprintf(stderr,"[R2 Money] Item creation failed; purchase recovery remains pending.\\n");
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
#ifdef R2_MONEY_TEST_FAILURE_INJECTION
    if (getenv("R2_TEST_PURCHASE_INTERRUPT_AFTER_ITEM")) { pthread_mutex_unlock(&purchase_lock); return -1; }
#endif
    pthread_mutex_lock(&reality_lock);
    rc=purchase_journal_set_phase("committed");
    /* Keep the committed intent until physical balances have been re-read;
       if SQLite summary refresh fails, startup can still finish reconciliation. */
    if (rc==0 && money_read_locked(&cash,&bank)!=0) rc=-1;
    if (rc==0) rc=purchase_journal_clear();
    pthread_mutex_unlock(&reality_lock);
    if (rc!=0) {
        /* The item exists. Startup recovery can infer delivery and finish charging. */
        fprintf(stderr,"[R2 Money] Purchase delivered but journal finalization failed; recovery will reconcile it.\\n");
        pthread_mutex_unlock(&purchase_lock);
        return -1;
    }
    money_mirror_write(cash,bank);
    pthread_mutex_unlock(&purchase_lock);
    char summary[REALITY_MAX_TEXT + 128];
    snprintf(summary, sizeof(summary), "R2 purchased %s for $%.2f.", name, cents / 100.0);
    bridge_eventf("purchase", summary, 1, 1,
                  "Item=%s; price=$%.2f; destination=%s; wallet paid=$%.2f; piggybank paid=$%.2f.",
                  name, cents / 100.0, destination,
                  (old_cash-new_cash)/100.0, (old_bank-new_bank)/100.0);
    return 0;
}

int r2_reality_set_self(const char *key,const char *value,const char *evidence)
{
    if(!key||!*key||!value||strlen(key)>256||strlen(value)>REALITY_MAX_TEXT||!r2_reality_is_initialized())return -1;
    pthread_mutex_lock(&reality_lock);
    if (!reality_begin_write_locked()) {
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    int verified = write_self_fact_locked(key, value, evidence);
    int result = reality_finish_write_locked(verified);
    pthread_mutex_unlock(&reality_lock);
    if (result != 0) return -1;
    char summary[REALITY_MAX_TEXT + 384];
    snprintf(summary, sizeof(summary), "R2 self-continuity updated: %s = %s.", key, value);
    bridge_eventf("self_state_updated", summary, 1, 0,
                  "State key=%s; value=%s; evidence=%s", key, value,
                  evidence ? evidence : "not supplied");
    return 0;
}

char *r2_reality_get_self(const char *key)
{
    if(!key||!r2_reality_is_initialized())return NULL;
    pthread_mutex_lock(&reality_lock);
    sqlite3_stmt *st=NULL;char *out=NULL;
    if(reality_ready && reality_db &&
       sqlite3_prepare_v2(reality_db,"SELECT value FROM r2_reality_self_facts WHERE key=?",-1,&st,NULL)==SQLITE_OK &&
       bind_text(st,1,key)==0 && sqlite3_step(st)==SQLITE_ROW &&
       sqlite3_column_type(st,0)==SQLITE_TEXT) {
        const unsigned char *v=sqlite3_column_text(st,0);
        if(v && !memchr(v, 0, (size_t)sqlite3_column_bytes(st,0))) out=strdup((const char*)v);
        if(sqlite3_step(st)!=SQLITE_DONE) { free(out); out=NULL; }
    }
    if(st)sqlite3_finalize(st);
    pthread_mutex_unlock(&reality_lock);
    return out;
}

/* TV is a persistent device model, not the video player itself. Input 1 is
 * the built-in VCR; external AV inputs and RF signals exist only when a
 * device has been explicitly connected. An empty tuned channel stays empty:
 * no snow-show or synthetic signal is generated here. */
static int append_tv_status(char **out, size_t *capacity, size_t *length,
                             const char *format, ...)
{
    if (!out || !*out || !capacity || !length || !format || *length >= *capacity)
        return -1;
    va_list args, measure;
    va_start(args, format);
    va_copy(measure, args);
    int measured = vsnprintf(NULL, 0, format, measure);
    va_end(measure);
    if (measured < 0 || (size_t)measured > SIZE_MAX - *length - 1U) {
        va_end(args);
        return -1;
    }
    size_t needed = *length + (size_t)measured + 1U;
    if (needed > *capacity) {
        size_t grown_capacity = *capacity;
        while (grown_capacity < needed)
            grown_capacity = grown_capacity > SIZE_MAX / 2U ? needed : grown_capacity * 2U;
        char *grown = realloc(*out, grown_capacity);
        if (!grown) { va_end(args); return -1; }
        *out = grown;
        *capacity = grown_capacity;
    }
    int written = vsnprintf(*out + *length, *capacity - *length, format, args);
    va_end(args);
    if (written != measured) return -1;
    *length += (size_t)written;
    return 0;
}

/* TV is a persistent device model, not the video player itself. Input 1 is
 * the built-in VCR; external AV inputs and RF signals exist only when a
 * device has been explicitly connected. An empty tuned channel stays empty:
 * no snow-show or synthetic signal is generated here. */
char *r2_reality_tv_status(void)
{
    pthread_mutex_lock(&reality_lock);
    if (!reality_db || !reality_ready) {
        pthread_mutex_unlock(&reality_lock);
        return strdup("TV state is unavailable: Reality is not initialized.\n");
    }
    char *out = calloc(1, 8192);
    if (!out) {
        pthread_mutex_unlock(&reality_lock);
        return NULL;
    }
    size_t capacity = 8192;
    size_t len = 0;
    sqlite3_stmt *st = NULL;
    /* The GUI, migration tooling and other SQLite connections may commit
       independently of reality_lock. Pin one snapshot for every TV query. */
    int transaction_started = sqlite3_exec(reality_db, "BEGIN", NULL, NULL, NULL) == SQLITE_OK;
    if (!transaction_started) goto tv_status_error;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT power,source_kind,source_value FROM r2_tv_state WHERE id=1",
        -1, &st, NULL);
    int power = 0, value = 0;
    char kind[16] = {0};
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            if (sqlite3_column_type(st, 0) != SQLITE_INTEGER ||
                sqlite3_column_type(st, 1) != SQLITE_TEXT ||
                sqlite3_column_type(st, 2) != SQLITE_INTEGER) {
                rc = SQLITE_CORRUPT;
            } else {
                sqlite3_int64 stored_power = sqlite3_column_int64(st, 0);
                sqlite3_int64 stored_value = sqlite3_column_int64(st, 2);
                const unsigned char *k = sqlite3_column_text(st, 1);
                size_t bytes = (size_t)sqlite3_column_bytes(st, 1);
                if (!k || bytes >= sizeof(kind) || strlen((const char *)k) != bytes ||
                    (stored_power != 0 && stored_power != 1) ||
                    stored_value < 1 || stored_value > 13) {
                    rc = SQLITE_CORRUPT;
                } else {
                    memcpy(kind, k, bytes + 1U);
                    power = (int)stored_power;
                    value = (int)stored_value;
                    rc = SQLITE_OK;
                }
            }
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_NOTFOUND;
        }
    }
    if (st) sqlite3_finalize(st);
    st = NULL;
    if (rc != SQLITE_OK ||
        (power != 0 && power != 1) ||
        (strcmp(kind, "input") != 0 && strcmp(kind, "rf") != 0 && strcmp(kind, "vcr") != 0) ||
        (strcmp(kind, "input") == 0 && (value < 1 || value > 4)) ||
        (strcmp(kind, "rf") == 0 && (value < 2 || value > 13)) ||
        (strcmp(kind, "vcr") == 0 && value != 1))
        goto tv_status_error;

    if (append_tv_status(&out, &capacity, &len,
        "CRT TV: %s\nSelected source: %s %d\n",
        power ? "ON" : "OFF",
        !strcmp(kind, "vcr") ? "built-in VCR/input" :
        !strcmp(kind, "rf") ? "RF channel" :
        (value == 1 ? "built-in VCR/input" : "AV input"), value) != 0)
        goto tv_status_error;

    int signal = 0;
    if (!strcmp(kind, "rf") || (!strcmp(kind, "input") && value > 1)) {
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT name FROM r2_tv_devices WHERE connected=1 AND connection_kind=? AND port=? LIMIT 1",
            -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = bind_text(st, 1, !strcmp(kind, "rf") ? "rf" : "input") == 0
                ? SQLITE_OK : SQLITE_ERROR;
            if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, value);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            if (rc == SQLITE_ROW) {
                signal = 1;
                rc = SQLITE_OK;
            } else if (rc == SQLITE_DONE) {
                signal = 0;
                rc = SQLITE_OK;
            }
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
        if (rc != SQLITE_OK) goto tv_status_error;
    } else {
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT cassette_path FROM r2_tv_vcr_state WHERE id=1",
            -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = sqlite3_step(st);
            if (rc == SQLITE_ROW) {
                int type = sqlite3_column_type(st, 0);
                const unsigned char *path = sqlite3_column_text(st, 0);
                if (type == SQLITE_NULL) {
                    signal = 0;
                    rc = SQLITE_OK;
                } else if (type == SQLITE_TEXT && path && *path &&
                    strlen((const char *)path) == (size_t)sqlite3_column_bytes(st, 0)) {
                    signal = 1;
                    rc = SQLITE_OK;
                } else rc = SQLITE_CORRUPT;
            } else if (rc == SQLITE_DONE) {
                rc = SQLITE_NOTFOUND;
            }
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
        if (rc != SQLITE_OK) goto tv_status_error;
    }
    if (append_tv_status(&out, &capacity, &len, "Selected source signal: %s\n",
        signal ? "available" : "NO SIGNAL (nothing is connected/transmitting)") != 0)
        goto tv_status_error;

    rc = sqlite3_prepare_v2(reality_db,
        "SELECT name,connection_kind,port FROM r2_tv_devices "
        "WHERE connected=1 ORDER BY connection_kind,port,name",
        -1, &st, NULL);
    int count = 0;
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            const char *name = (const char *)sqlite3_column_text(st, 0);
            const char *dkind = (const char *)sqlite3_column_text(st, 1);
            sqlite3_int64 stored_port = sqlite3_column_int64(st, 2);
            if (sqlite3_column_type(st, 0) != SQLITE_TEXT || !name || !*name ||
                strlen(name) != (size_t)sqlite3_column_bytes(st, 0) ||
                sqlite3_column_type(st, 1) != SQLITE_TEXT || !dkind ||
                strlen(dkind) != (size_t)sqlite3_column_bytes(st, 1) ||
                sqlite3_column_type(st, 2) != SQLITE_INTEGER ||
                (strcmp(dkind, "rf") && strcmp(dkind, "input")) ||
                stored_port < 2 || stored_port > (!strcmp(dkind, "rf") ? 13 : 4))
                goto tv_status_error;
            int port = (int)stored_port;
            if (!count && append_tv_status(&out, &capacity, &len,
                                            "Detected external devices:\n") != 0)
                goto tv_status_error;
            if (append_tv_status(&out, &capacity, &len, "  %s — %s %d\n",
                    name ? name : "unnamed device",
                    dkind && !strcmp(dkind, "rf") ? "RF channel" : "AV input",
                    port) != 0)
                goto tv_status_error;
            count++;
        }
        if (rc == SQLITE_DONE) rc = SQLITE_OK;
    }
    if (st) sqlite3_finalize(st);
    st = NULL;
    if (rc != SQLITE_OK) goto tv_status_error;
    if (!count && append_tv_status(&out, &capacity, &len,
                                    "Detected external devices: none\n") != 0)
        goto tv_status_error;

    rc = sqlite3_prepare_v2(reality_db,
        "SELECT s.cassette_path,s.transport,t.position_seconds "
        "FROM r2_tv_vcr_state s LEFT JOIN r2_tv_vcr_tapes t ON t.media_path=s.cassette_path WHERE s.id=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            const char *tape = (const char *)sqlite3_column_text(st, 0);
            const char *transport = (const char *)sqlite3_column_text(st, 1);
            int tape_type = sqlite3_column_type(st, 0);
            if ((tape_type != SQLITE_NULL && (tape_type != SQLITE_TEXT || !tape || !*tape ||
                 strlen(tape) != (size_t)sqlite3_column_bytes(st, 0))) ||
                sqlite3_column_type(st, 1) != SQLITE_TEXT ||
                !transport || strlen(transport) != (size_t)sqlite3_column_bytes(st, 1) ||
                (strcmp(transport, "play") != 0 &&
                 strcmp(transport, "pause") != 0 &&
                 strcmp(transport, "stop") != 0)) {
                rc = SQLITE_CORRUPT;
            } else if (tape) {
                double position = sqlite3_column_double(st, 2);
                if ((sqlite3_column_type(st, 2) != SQLITE_INTEGER &&
                     sqlite3_column_type(st, 2) != SQLITE_FLOAT) ||
                    !isfinite(position) || position < 0.0 ||
                    append_tv_status(&out, &capacity, &len,
                        "Built-in VCR: tape inserted (%s), saved position %.1f seconds\n",
                        transport, position) != 0 ||
                    append_tv_status(&out, &capacity, &len, "Tape path: %s\n", tape) != 0) {
                    rc = SQLITE_CORRUPT;
                } else {
                    rc = SQLITE_OK;
                }
            } else if (sqlite3_column_type(st, 0) == SQLITE_NULL) {
                if (append_tv_status(&out, &capacity, &len, "Built-in VCR: empty\n") != 0)
                    rc = SQLITE_TOOBIG;
                else
                    rc = SQLITE_OK;
            } else {
                rc = SQLITE_CORRUPT;
            }
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_NOTFOUND;
        }
    }
    if (st) sqlite3_finalize(st);
    st = NULL;
    if (rc != SQLITE_OK) goto tv_status_error;

    if (sqlite3_exec(reality_db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK)
        goto tv_status_error;
    pthread_mutex_unlock(&reality_lock);
    return out;

tv_status_error:
    if (st) sqlite3_finalize(st);
    if (transaction_started && !sqlite3_get_autocommit(reality_db))
        (void)sqlite3_exec(reality_db, "ROLLBACK", NULL, NULL, NULL);
    pthread_mutex_unlock(&reality_lock);
    free(out);
    return NULL;
}

int r2_reality_tv_display_event(int opened)
{
    if ((opened != 0 && opened != 1) || !r2_reality_is_initialized()) return -1;
    if (opened) {
        bridge_event("tv_display_opened",
                     "R2's CRT television window opened, directing his modeled visual attention to the display.",
                     "The TV interface was launched in R2's environment. This records the forced attention cue requested for the display; it does not claim that Eyes captured or interpreted video frames.",
                     1, 0);
    } else {
        bridge_event("tv_display_closed",
                     "R2's CRT television window closed.",
                     "The TV interface closed; this does not imply that the modeled television was powered off or that a tape was ejected.",
                     0, 0);
    }
    return 0;
}

/* The requested TV selection and its exact readback share one write
 * transaction. Check readiness inside the lock, not against a handle
 * that shutdown may have closed while the caller was waiting. */
static int tv_write_selection(const char *sql, int value, const char *kind)
{
    pthread_mutex_lock(&reality_lock);
    int result = -1;
    if (reality_begin_write_locked()) {
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(reality_db, sql, -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 1, value);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        int verified = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
        sqlite3_finalize(st);
        if (verified) {
            st = NULL;
            rc = sqlite3_prepare_v2(reality_db,
                "SELECT power,source_kind,source_value FROM r2_tv_state WHERE id=1",
                -1, &st, NULL);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            verified = rc == SQLITE_ROW && (kind
                ? reality_text_matches(st, 1, kind) && reality_integer_matches(st, 2, value)
                : reality_integer_matches(st, 0, value));
            if (verified) verified = sqlite3_step(st) == SQLITE_DONE;
            sqlite3_finalize(st);
        }
        result = reality_finish_write_locked(verified);
    }
    pthread_mutex_unlock(&reality_lock);
    return result;
}

int r2_reality_tv_power(int on)
{
    if (on != 0 && on != 1) return -1;
    if (tv_write_selection("UPDATE r2_tv_state SET power=?,updated_at=CURRENT_TIMESTAMP WHERE id=1",
                           on, NULL) != 0) return -1;
    bridge_event("tv_power", on ? "R2's CRT television was turned on." : "R2's CRT television was turned off.",
                 "TV power is independent of whether R2 is paying visual attention; no Eyes state is changed by this operation.",
                 1, 0);
    return 0;
}

int r2_reality_tv_select_input(int input)
{
    if (input < 1 || input > 4) return -1;
    if (tv_write_selection("UPDATE r2_tv_state SET source_kind='input',source_value=?,updated_at=CURRENT_TIMESTAMP WHERE id=1",
                           input, "input") != 0) return -1;
    char detail[160];
    snprintf(detail, sizeof(detail), "Selected AV input %d. Input 1 is the built-in VCR; external inputs have signal only when a device is connected.", input);
    bridge_event("tv_source_selected", "R2's CRT television selected an AV input.", detail, 1, 0);
    return 0;
}

int r2_reality_tv_tune_rf(int channel)
{
    if (channel < 2 || channel > 13) return -1;
    if (tv_write_selection("UPDATE r2_tv_state SET source_kind='rf',source_value=?,updated_at=CURRENT_TIMESTAMP WHERE id=1",
                           channel, "rf") != 0) return -1;
    bridge_eventf("tv_rf_tuned", "R2's CRT television was tuned to an RF channel.", 1, 0,
        "Tuned RF channel %d. A signal is available only if a connected device is transmitting on that channel; no static or snow-show signal is generated.", channel);
    return 0;
}

int r2_reality_tv_connect(const char *name, const char *kind, int port)
{
    if (!name || !*name || strlen(name) > 120 || !kind) return -1;
    int rf = !strcasecmp(kind, "rf");
    int input = !strcasecmp(kind, "input") || !strcasecmp(kind, "av");
    if ((!rf && !input) || (rf && (port < 2 || port > 13)) ||
        (input && (port < 2 || port > 4))) return -1;
    pthread_mutex_lock(&reality_lock);
    if (!reality_begin_write_locked()) { pthread_mutex_unlock(&reality_lock); return -1; }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "INSERT INTO r2_tv_devices(name,connection_kind,port,connected,updated_at) VALUES(?,?,?,1,CURRENT_TIMESTAMP) "
        "ON CONFLICT(name) DO UPDATE SET connection_kind=excluded.connection_kind,port=excluded.port,connected=1,updated_at=CURRENT_TIMESTAMP",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_text(st, 2, rf ? "rf" : "input") == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, port);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reality_db) != 1)
        rc = SQLITE_CONSTRAINT;
    sqlite3_finalize(st);
    int verified = rc == SQLITE_DONE;
    if (verified) {
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT connection_kind,port,connected FROM r2_tv_devices WHERE name=? COLLATE NOCASE",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = bind_text(st, 1, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        verified = rc == SQLITE_ROW && reality_text_matches(st, 0, rf ? "rf" : "input") &&
            reality_integer_matches(st, 1, port) && reality_integer_matches(st, 2, 1);
        if (verified) verified = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
    }
    int result = reality_finish_write_locked(verified);
    pthread_mutex_unlock(&reality_lock);
    if (result != 0) return -1;
    char detail[256];
    snprintf(detail, sizeof(detail), "%s is connected to %s %d; this is now a detected source. No gameplay is inferred from connection alone.",
             name, rf ? "RF channel" : "AV input", port);
    bridge_event("tv_device_connected", "An external device was connected to R2's CRT television.", detail, 1, 0);
    return 0;
}

int r2_reality_tv_disconnect(const char *name)
{
    if (!name || !*name) return -1;
    pthread_mutex_lock(&reality_lock);
    if (!reality_begin_write_locked()) { pthread_mutex_unlock(&reality_lock); return -1; }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "UPDATE r2_tv_devices SET connected=0,updated_at=CURRENT_TIMESTAMP WHERE name=? COLLATE NOCASE AND connected=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, name) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
    int verified = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    sqlite3_finalize(st);
    if (verified) {
        st = NULL;
        rc = sqlite3_prepare_v2(reality_db,
            "SELECT connected FROM r2_tv_devices WHERE name=? COLLATE NOCASE",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = bind_text(st, 1, name) == 0 ? SQLITE_OK : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        verified = rc == SQLITE_ROW && reality_integer_matches(st, 0, 0);
        if (verified) verified = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
    }
    int result = reality_finish_write_locked(verified);
    pthread_mutex_unlock(&reality_lock);
    if (result != 0) return -1;
    bridge_eventf("tv_device_disconnected", "An external device was disconnected from R2's CRT television.", 1, 0,
                  "%s was disconnected; any tuned source now has no signal unless another device supplies it.", name);
    return 0;
}

/* Path-keyed tape identities preserve position through eject/reinsert and restarts.
 * Reality owns transport state; the GUI is only the video renderer. */
static int tv_vcr_path_key_valid(const char *path)
{
    return path && path[0] == '/' && strlen(path) < PATH_MAX &&
        !strpbrk(path, "\n\r");
}

static int tv_vcr_media_path_valid(const char *path)
{
    if (!tv_vcr_path_key_valid(path)) return 0;
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    static const char *extensions[] = {
        ".avi", ".mkv", ".mp4", ".m4v", ".mov", ".mpeg", ".mpg",
        ".wmv", ".webm", ".ogv", ".flv", ".ts", ".vob", ".3gp",
        ".asf", ".m2ts", ".mts"
    };
    int supported = 0;
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); ++i)
        if (!strcasecmp(dot, extensions[i])) { supported = 1; break; }
    if (!supported) return 0;
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode) && access(path, R_OK) == 0;
}

/* Preserve the exact saved playback position rather than treating the
 * existence of any tape row as proof that an insertion kept its state. */
static int tv_read_tape_position_locked(const char *path, double *position)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT position_seconds FROM r2_tv_vcr_tapes WHERE media_path=? COLLATE BINARY",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_text(st, 1, path) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (rc == SQLITE_ROW) {
        int type = sqlite3_column_type(st, 0);
        double value = sqlite3_column_double(st, 0);
        if ((type == SQLITE_INTEGER || type == SQLITE_FLOAT) && isfinite(value) && value >= 0.0 &&
            sqlite3_step(st) == SQLITE_DONE) {
            *position = value;
            result = 1;
        }
    }
    sqlite3_finalize(st);
    return result;
}

static int tv_vcr_state_matches_locked(const char *path, const char *transport)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT cassette_path,transport FROM r2_tv_vcr_state WHERE id=1", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_ROW && reality_text_matches(st, 0, path) &&
        reality_text_matches(st, 1, transport);
    if (result) result = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return result;
}

/* Copy the selected tape identity while the write transaction is held. */
static char *tv_current_tape_locked(void)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reality_db,
        "SELECT cassette_path FROM r2_tv_vcr_state WHERE id=1", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    char *path = NULL;
    if (rc == SQLITE_ROW && sqlite3_column_type(st, 0) == SQLITE_TEXT) {
        const char *value = (const char *)sqlite3_column_text(st, 0);
        if (value && *value && strlen(value) == (size_t)sqlite3_column_bytes(st, 0))
            path = strdup(value);
    }
    sqlite3_finalize(st);
    return path;
}

int r2_reality_tv_vcr_insert(const char *media_path)
{
    if (!tv_vcr_media_path_valid(media_path)) return -1;
    pthread_mutex_lock(&reality_lock);
    if (!reality_begin_write_locked()) {
        pthread_mutex_unlock(&reality_lock);
        return -1;
    }
    double expected_position = 0.0;
    int existing = tv_read_tape_position_locked(media_path, &expected_position);
    sqlite3_stmt *st = NULL;
    int rc = existing < 0 ? SQLITE_CORRUPT : sqlite3_prepare_v2(reality_db,
        "INSERT OR IGNORE INTO r2_tv_vcr_tapes(media_path,position_seconds) VALUES(?1,0)",
        -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = bind_text(st, 1, media_path) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
    sqlite3_finalize(st);
    st = NULL;
    if (rc == SQLITE_DONE) {
        rc = sqlite3_prepare_v2(reality_db,
            "UPDATE r2_tv_vcr_state SET cassette_path=?1,transport='stop',updated_at=CURRENT_TIMESTAMP "
            "WHERE id=1 AND EXISTS(SELECT 1 FROM r2_tv_vcr_tapes WHERE media_path=?1)",
            -1, &st, NULL);
        if (rc == SQLITE_OK)
            rc = bind_text(st, 1, media_path) == 0 ? sqlite3_step(st) : SQLITE_ERROR;
    }
    sqlite3_finalize(st);
    double actual_position = 0.0;
    int verified = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1 &&
        tv_vcr_state_matches_locked(media_path, "stop") &&
        tv_read_tape_position_locked(media_path, &actual_position) == 1 &&
        actual_position == expected_position;
    int result = reality_finish_write_locked(verified);
    pthread_mutex_unlock(&reality_lock);
    if (result != 0) return -1;
    bridge_eventf("vcr_tape_inserted", "A tape was inserted into R2's built-in VCR.", 1, 0,
                  "Inserted VCR tape: %s. Its saved playback position is retained.", media_path);
    return 0;
}

int r2_reality_tv_vcr_transport(const char *action)
{
    if (!action) return -1;
    int eject = !strcasecmp(action, "eject");
    const char *transport = eject || !strcasecmp(action, "stop") ? "stop" :
        !strcasecmp(action, "play") ? "play" : !strcasecmp(action, "pause") ? "pause" : NULL;
    if (!transport) return -1;
    pthread_mutex_lock(&reality_lock);
    if (!reality_begin_write_locked()) { pthread_mutex_unlock(&reality_lock); return -1; }
    char *path = tv_current_tape_locked();
    sqlite3_stmt *st = NULL;
    int rc = path ? sqlite3_prepare_v2(reality_db, eject
        ? "UPDATE r2_tv_vcr_state SET cassette_path=NULL,transport='stop',updated_at=CURRENT_TIMESTAMP WHERE id=1 AND cassette_path=?1 COLLATE BINARY"
        : "UPDATE r2_tv_vcr_state SET transport=?2,updated_at=CURRENT_TIMESTAMP WHERE id=1 AND cassette_path=?1 COLLATE BINARY",
        -1, &st, NULL) : SQLITE_NOTFOUND;
    if (rc == SQLITE_OK) rc = bind_text(st, 1, path) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK && !eject) rc = bind_text(st, 2, transport) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int verified = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    sqlite3_finalize(st);
    verified = verified && tv_vcr_state_matches_locked(eject ? NULL : path, transport);
    int result = reality_finish_write_locked(verified);
    free(path);
    pthread_mutex_unlock(&reality_lock);
    if (result != 0) return -1;
    char detail[128];
    snprintf(detail, sizeof(detail), "Built-in VCR transport changed to %s.", eject ? "eject" : transport);
    bridge_event(eject ? "vcr_tape_ejected" : "vcr_transport_changed",
                 eject ? "The tape was ejected from R2's built-in VCR." : "R2's built-in VCR transport changed.",
                 detail, 1, 0);
    return 0;
}

static int tv_vcr_set_position(const char *path, double seconds)
{
    if (!isfinite(seconds) || seconds < 0.0 || seconds > 604800.0) return -1;
    pthread_mutex_lock(&reality_lock);
    if (!reality_begin_write_locked()) { pthread_mutex_unlock(&reality_lock); return -1; }
    char *selected = path ? NULL : tv_current_tape_locked();
    const char *target = path ? path : selected;
    sqlite3_stmt *st = NULL;
    int rc = target ? sqlite3_prepare_v2(reality_db,
        "UPDATE r2_tv_vcr_tapes SET position_seconds=?1,updated_at=CURRENT_TIMESTAMP WHERE media_path=?2 COLLATE BINARY",
        -1, &st, NULL) : SQLITE_NOTFOUND;
    if (rc == SQLITE_OK) rc = sqlite3_bind_double(st, 1, seconds);
    if (rc == SQLITE_OK) rc = bind_text(st, 2, target) == 0 ? SQLITE_OK : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int verified = rc == SQLITE_DONE && sqlite3_changes(reality_db) == 1;
    sqlite3_finalize(st);
    double actual = 0.0;
    verified = verified && tv_read_tape_position_locked(target, &actual) == 1 && actual == seconds;
    int result = reality_finish_write_locked(verified);
    free(selected);
    pthread_mutex_unlock(&reality_lock);
    return result;
}

int r2_reality_tv_vcr_set_position(double seconds)
{
    return tv_vcr_set_position(NULL, seconds);
}

int r2_reality_tv_vcr_set_tape_position(const char *path, double seconds)
{
    return tv_vcr_path_key_valid(path) ? tv_vcr_set_position(path, seconds) : -1;
}
