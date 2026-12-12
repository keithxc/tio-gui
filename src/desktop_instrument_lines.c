/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include "desktop_internal.h"
#include "desktop_instrument.h"
#include "desktop_capture_baud.h"
#include "crt_lines.h"
#include "serial_composer.h"
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#include <poll.h>
#endif

/* No serial descriptor is retained, and terminal output is never modem evidence.
 * Every operation borrows only the current child's already-open tty. */
typedef struct {
    guint64 generation, start;
    GPid pid;
    gchar *device;
    gint64 next_read;
    struct stat tty;
    gboolean have_tty;
    TioDesktopCaptureBaud capture_baud;
} Modem;
typedef struct {
    GWeakRef host;
    guint64 generation, start;
    GPid pid;
    gchar *device, *path;
    guint timer, attempts, line;
    glong row, column;
    int bit, restore;
    gboolean pulse, sent, input_enabled;
    VtePty *pty;
    struct stat control;
    gboolean have_control;
} Command;
static TioTab *resolve(GtkWidget *host)
{
    TioTab *t = g_object_get_data(G_OBJECT(host), "instrument-tab");
    return t && !t->close_requested ? t : NULL;
}
static gboolean connected(TioTab *t)
{ return t->child_pid > 0 && t->observed_connected && !t->close_requested; }
static gboolean busy(TioTab *t)
{
    return tio_composer_active(t->content) || tio_transfer_active(t->transfer) || t->line_command_timer ||
        g_object_get_data(G_OBJECT(t->content), "line-preparing") || t->quick_send_timer ||
        tio_sequence_runner_active(t->sequence_runner) || (t->raw && t->raw->sending);
}
static void modem_free(gpointer data)
{ Modem *m = data; tio_desktop_capture_baud_reset(&m->capture_baud); g_free(m->device); g_free(m); }
static Modem *modem(TioTab *t)
{
    Modem *m = g_object_get_data(G_OBJECT(t->content), "instrument-modem");
    if (!m) {
        m = g_new0(Modem, 1);
        g_object_set_data_full(G_OBJECT(t->content), "instrument-modem", m, modem_free);
    }
    return m;
}
static void publish(TioTab *t, guint supported, guint high)
{
    if (!g_strcmp0(t->config.flow, "hard") || t->config.rs485) supported &= ~2u;
    tio_capture_lines(t->capture, supported, ~high, supported, g_get_monotonic_time());
    g_object_set_data(G_OBJECT(t->content), "lines-supported", GUINT_TO_POINTER(supported));
    g_object_set_data(G_OBJECT(t->content), "lines-high", GUINT_TO_POINTER(high & supported));
    GtkWidget *row = g_object_get_data(G_OBJECT(t->content), "instrument-lines");
    if (row) tio_crt_lines_refresh(row);
}
static guint64 process_start(GPid pid)
{
#ifdef __linux__
    g_autofree gchar *path = g_strdup_printf("/proc/%d/stat", (int)pid);
    g_autofree gchar *text = NULL;
    if (!g_file_get_contents(path, &text, NULL, NULL)) return 0;
    char *p = strrchr(text, ')');
    if (!p || p[1] != ' ') return 0;
    g_auto(GStrv) fields = g_strsplit(p + 2, " ", 0);
    if (g_strv_length(fields) <= 19) return 0;
    return g_ascii_strtoull(fields[19], NULL, 10); /* field 22, after comm */
#else
    (void)pid; return 0;
#endif
}
static gboolean identity(TioTab *t, guint64 gen, GPid pid, guint64 start, const char *device)
{
    return connected(t) && t->connection_generation == gen && t->child_pid == pid &&
        !g_strcmp0(t->observed_device, device) && start && process_start(pid) == start;
}
static gboolean same_tty(const struct stat *a, const struct stat *b)
{
    return S_ISCHR(a->st_mode) && S_ISCHR(b->st_mode) && a->st_dev == b->st_dev &&
        a->st_ino == b->st_ino && a->st_rdev == b->st_rdev;
}
static int borrow(TioTab *t)
{
#if defined(__linux__) && defined(SYS_pidfd_open) && defined(SYS_pidfd_getfd) && defined(F_DUPFD_CLOEXEC)
    Modem *m = modem(t);
    if (!identity(t, m->generation, m->pid, m->start, m->device)) { errno = ESTALE; return -1; }
    struct stat target, info;
    if (!m->device || !m->have_tty || stat(m->device, &target) || !same_tty(&target, &m->tty)) { errno = ENODEV; return -1; }
    /* Exclude both the VTE master and the child's standard/control tty. */
    VtePty *pty = t->terminal ? vte_terminal_get_pty(t->terminal) : NULL;
    if (pty && !fstat(vte_pty_get_fd(pty), &info) && same_tty(&target, &info)) { errno = ENODEV; return -1; }
#ifdef TIOCGPTN
    unsigned int number;
    if (pty && !ioctl(vte_pty_get_fd(pty), TIOCGPTN, &number)) {
        g_autofree gchar *slave = g_strdup_printf("/dev/pts/%u", number);
        if (!stat(slave, &info) && same_tty(&target, &info)) { errno = ENODEV; return -1; }
    }
#endif
    for (int i = 0; i < 3; ++i) {
        g_autofree gchar *path = g_strdup_printf("/proc/%d/fd/%d", (int)m->pid, i);
        if (!stat(path, &info) && same_tty(&target, &info)) { errno = ENODEV; return -1; }
    }
    int pidfd = (int)syscall(SYS_pidfd_open, m->pid, 0);
    if (pidfd < 0) return -1;
    g_autofree gchar *directory = g_strdup_printf("/proc/%d/fd", (int)m->pid);
    g_autoptr(GDir) dir = g_dir_open(directory, 0, NULL);
    int result = -1, saved = ENODEV;
    const char *entry;
    while (dir && (entry = g_dir_read_name(dir))) {
        char *end; gint64 remote = g_ascii_strtoll(entry, &end, 10);
        if (!*entry || *end || remote <= 2 || remote > G_MAXINT) continue;
        g_autofree gchar *path = g_build_filename(directory, entry, NULL);
        if (stat(path, &info) || !same_tty(&target, &info)) continue;
        int copy = (int)syscall(SYS_pidfd_getfd, pidfd, (int)remote, 0);
        if (copy < 0) { saved = errno; break; }
        /* pidfd_getfd specifies CLOEXEC; enforce it even on compatibility kernels. */
        result = fcntl(copy, F_DUPFD_CLOEXEC, 3); saved = errno; close(copy);
        struct pollfd live = {.fd = pidfd, .events = POLLIN};
        if (result >= 0 && (!fstat(result, &info) && same_tty(&target, &info)) &&
            isatty(result) && poll(&live, 1, 0) == 0 &&
            !stat(path, &info) && same_tty(&target, &info) &&
            !stat(m->device, &info) && same_tty(&target, &info) &&
            identity(t, m->generation, m->pid, m->start, m->device)) break;
        if (result >= 0) close(result);
        result = -1; saved = ESTALE; break;
    }
    close(pidfd); if (result < 0) errno = saved;
    return result;
#else
    (void)t; errno = ENOSYS; return -1;
#endif
}
static gboolean read_lines(TioTab *t, int fd, int *bits)
{
#if defined(TIOCMGET) && defined(TIOCM_DTR) && defined(TIOCM_RTS) && defined(TIOCM_CTS) && defined(TIOCM_DSR) && defined(TIOCM_CAR) && defined(TIOCM_RI)
    if (ioctl(fd, TIOCMGET, bits) == 0) {
        const int masks[] = {TIOCM_DTR, TIOCM_RTS, TIOCM_CTS, TIOCM_DSR, TIOCM_CAR, TIOCM_RI};
        guint high = 0;
        /* tio reports electrical, active-low levels for outputs AND inputs. */
        for (guint i = 0; i < G_N_ELEMENTS(masks); ++i) if (!(*bits & masks[i])) high |= 1u << i;
        publish(t, 63, high); return TRUE;
    }
#else
    (void)fd; (void)bits; errno = ENOTSUP;
#endif
    publish(t, 0, 0); return FALSE;
}
static void failure(TioTab *t, const char *operation, int error)
{
    publish(t, 0, 0);
    g_autofree gchar *message = g_strdup_printf("%s: %s", operation, g_strerror(error));
    set_status(t, message);
}
static gboolean set_bit(int fd, int bit, gboolean asserted)
{
#if defined(TIOCMBIS) && defined(TIOCMBIC)
    return ioctl(fd, asserted ? TIOCMBIS : TIOCMBIC, &bit) == 0;
#else
    (void)fd; (void)bit; (void)asserted; errno = ENOTSUP; return FALSE;
#endif
}
static gboolean command_current(TioTab *t, Command *c)
{ return identity(t, c->generation, c->pid, c->start, c->device); }
static gboolean reset_pulse(TioTab *t, Command *c)
{
    if (!command_current(t, c)) return FALSE;
    int fd = borrow(t);
    if (fd < 0) { failure(t, _("Serial pulse reset handle unavailable"), errno); return FALSE; }
    gboolean ok = FALSE;
#ifdef TIOCCBRK
    if (!c->bit) ok = ioctl(fd, TIOCCBRK) == 0;
#endif
    if (c->bit) ok = set_bit(fd, c->bit, c->restore != 0);
    int error = errno, bits;
    if (ok && c->bit) {
        ok = read_lines(t, fd, &bits); error = ok ? EIO : errno;
        ok = ok && !!(bits & c->bit) == !!c->restore;
    }
    close(fd);
    if (ok && !c->bit && t->capture) {
        const char *message = "Break cleared (driver acknowledged)";
        tio_capture_record(t->capture, TIO_CAPTURE_LINES, (const guint8 *)message, strlen(message), g_get_monotonic_time());
    }
    if (!ok) failure(t, _("Serial pulse reset failed"), error ? error : EIO);
    return ok;
}
static void command_free(gpointer data)
{
    Command *c = data; g_autoptr(GtkWidget) host = g_weak_ref_get(&c->host);
    TioTab *t = host ? resolve(host) : NULL;
    if (t) {
        if (c->pulse) reset_pulse(t, c);
        if (g_object_get_data(G_OBJECT(host), "line-preparing") == c)
            g_object_set_data(G_OBJECT(host), "line-preparing", NULL);
        if (c->timer && t->line_command_timer == c->timer) {
            t->line_command_timer = 0;
            g_clear_pointer(&t->line_command_path, g_free);
            vte_terminal_set_input_enabled(t->terminal, c->input_enabled);
        }
        tio_composer_refresh(host);
    }
    g_clear_object(&c->pty);
    g_weak_ref_clear(&c->host); g_free(c->device); g_free(c->path); g_free(c);
}
void desktop_instrument_lines_cancel(TioTab *t)
{
    /* Call BEFORE generation/observed state changes or instrument-tab removal.
     * Destruction restores a pulse only to its original, still-current tty. */
    if (!t) return;
    if (t->line_command_timer) { guint timer = t->line_command_timer; g_source_remove(timer); t->line_command_timer = 0; }
    if (!t->content) return;
    tio_desktop_capture_baud_reset(&modem(t)->capture_baud);
    g_object_set_data(G_OBJECT(t->content), "line-preparing", NULL);
    publish(t, 0, 0);
}
static gboolean pulse_done(gpointer data)
{
    Command *c = data; g_autoptr(GtkWidget) host = g_weak_ref_get(&c->host);
    TioTab *t = host ? resolve(host) : NULL;
    if (t && command_current(t, c)) {
        gboolean ok = reset_pulse(t, c);
        set_status(t, ok ? _("Serial pulse completed and reset") : _("Serial pulse failed; reset could not be confirmed"));
    } else if (t) { publish(t, 0, 0); set_status(t, _("Serial pulse cancelled: connection changed")); }
    c->pulse = FALSE; return G_SOURCE_REMOVE;
}
static Command *command_new(TioTab *t)
{
    Command *c = g_new0(Command, 1); Modem *m = modem(t);
    g_weak_ref_init(&c->host, t->content); c->generation = t->connection_generation;
    c->pid = t->child_pid; c->start = m->start; c->device = g_strdup(t->observed_device);
    c->input_enabled = vte_terminal_get_input_enabled(t->terminal);
    VtePty *pty = vte_terminal_get_pty(t->terminal);
    if (pty) { c->pty = g_object_ref(pty); c->have_control = !fstat(vte_pty_get_fd(pty), &c->control); }
    return c;
}
gboolean desktop_instrument_lines_current(TioTab *t)
{
    Modem *m = modem(t);
    /* No /proc traversal on UI state/hover. Real operations validate starttime. */
    return connected(t) && m->generation == t->connection_generation && m->pid == t->child_pid &&
        !g_strcmp0(m->device, t->observed_device);
}
TioCrtLinesState desktop_instrument_line_state(TioTab *t)
{
    TioCrtLinesState s = {0};
    if (!t || !t->content) return s;
    s.connected = connected(t);
    if (desktop_instrument_lines_current(t)) {
        s.supported = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(t->content), "lines-supported")) & 63u;
        /* Stored values retain tio's legacy electrical convention. The shared
         * panel, like native/Windows, reports driver-asserted modem bits. */
        s.high = s.supported & ~GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(t->content), "lines-high"));
    }
    if (!g_strcmp0(t->config.flow, "hard") || t->config.rs485) s.supported &= ~2u;
    s.high &= s.supported; s.acknowledged = s.supported;
    s.busy = busy(t); return s;
}
void desktop_instrument_lines_tick(TioTab *t)
{
    Modem *m = modem(t);
    if (!desktop_instrument_lines_current(t)) {
        desktop_instrument_lines_cancel(t);
        m->generation = t->connection_generation; m->pid = t->child_pid;
        g_free(m->device); m->device = g_strdup(t->observed_device);
        m->start = connected(t) ? process_start(t->child_pid) : 0; m->next_read = 0;
        m->have_tty = m->device && !stat(m->device, &m->tty) && S_ISCHR(m->tty.st_mode);
    }
    gboolean sample_baud = tio_desktop_capture_baud_sync(&m->capture_baud, connected(t) ? t->capture : NULL);
    if (!connected(t) || busy(t) || g_get_monotonic_time() < m->next_read) return;
    /* Failed permission/unsupported probes back off; neither path touches PTY. */
    m->next_read = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    int fd = borrow(t), bits;
    if (fd < 0) { publish(t, 0, 0); m->next_read += 7 * G_TIME_SPAN_SECOND; return; }
    if (sample_baud) tio_desktop_capture_baud_sample(&m->capture_baud, t->capture, fd);
    if (!read_lines(t, fd, &bits)) m->next_read += 7 * G_TIME_SPAN_SECOND;
    close(fd);
}

static gboolean manual_current(TioTab *t, Command *c)
{
#ifdef __linux__
    if (!c->start) return FALSE;
#endif
    return connected(t) && c->generation == t->connection_generation && c->pid == t->child_pid &&
        !g_strcmp0(c->device, t->observed_device) && (!c->start || process_start(c->pid) == c->start);
}
/* Deliberately bypass input_enabled only for these explicit CLI controls.
 * This is the captured VTE master, never a borrowed serial descriptor. */
static gboolean cli_write(TioTab *t, Command *c, const char *bytes)
{
    struct stat now;
    gboolean allowed = !strcmp(bytes, "\x14" "r") || !strcmp(bytes, "\x14" "b") ||
        !strcmp(bytes, "\x14" "p0") || !strcmp(bytes, "\x14" "p1");
    if (c->path) {
        g_autofree gchar *path = g_strconcat(c->path, "\r", NULL);
        allowed |= !strcmp(bytes, path);
    }
    if (!allowed || !manual_current(t, c) || !c->pty || !c->have_control ||
        vte_terminal_get_pty(t->terminal) != c->pty) goto failed;
    int fd = vte_pty_get_fd(c->pty), flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fstat(fd, &now) || !same_tty(&now, &c->control) || !ptsname(fd) ||
        (modem(t)->have_tty && same_tty(&now, &modem(t)->tty)) ||
        fcntl(fd, F_SETFL, flags | O_NONBLOCK)) goto failed;
    gsize length = strlen(bytes), offset = 0;
    guint interrupts = 0;
    while (offset < length) {
        ssize_t count = write(fd, bytes + offset, length - offset);
        if (count > 0) offset += (gsize)count;
        else if (count < 0 && errno == EINTR && ++interrupts < 4) continue;
        else goto failed; /* Includes zero, EAGAIN and a partial command. */
    }
    return TRUE;
failed:
    c->attempts = 101;
    set_status(t, _("Manual CLI write failed; disconnect to cancel the pending command"));
    return FALSE;
}
/* Advanced actions ONLY: preserve the baseline tio command path. Prompt text
 * is merely a bounded filename handshake, NEVER a source of modem truth.
 * Only use at tio's normal input prompt; a timeout keeps input reserved until
 * disconnect because the CLI may still be awaiting a filename. */
static gboolean manual_prompt(gpointer data)
{
    Command *c = data; g_autoptr(GtkWidget) host = g_weak_ref_get(&c->host);
    TioTab *t = host ? resolve(host) : NULL;
    if (!t || !manual_current(t, c)) return G_SOURCE_REMOVE;
    if (c->sent) return G_SOURCE_REMOVE;
    if (c->line == 1 && (!g_strcmp0(t->config.flow, "hard") || t->config.rs485)) {
        c->attempts = 101;
        set_status(t, _("RTS ownership changed; disconnect to cancel the pending tio prompt"));
    }
    if (c->attempts >= 100) {
        if (c->attempts == 100) { c->attempts = 101; set_status(t, _("Could not recognize tio prompt; disconnect to cancel the command")); }
        g_source_set_ready_time(g_main_current_source(), g_get_monotonic_time() + G_TIME_SPAN_SECOND);
        return G_SOURCE_CONTINUE;
    }
    ++c->attempts;
    glong column, row; vte_terminal_get_cursor_position(t->terminal, &column, &row);
    if (row < c->row || row - c->row > 8) return G_SOURCE_CONTINUE;
#if VTE_CHECK_VERSION(0, 78, 0)
    g_autofree gchar *text = vte_terminal_get_text_range_format(t->terminal, VTE_FORMAT_TEXT,
        c->row, c->column, row, column, NULL);
#else
    g_autofree gchar *text = vte_terminal_get_text_range(t->terminal,
        c->row, c->column, row, column, NULL, NULL, NULL);
#endif
    /* Reject an old scrollback prompt and anything except a newly emitted
     * complete final prompt. Device output can never establish line state. */
    if (!text) return G_SOURCE_CONTINUE;
    g_strchomp(text);
    if (!g_str_has_suffix(text, "Enter file name:")) return G_SOURCE_CONTINUE;
    g_autofree gchar *response = g_strconcat(c->path, "\r", NULL);
    if (!cli_write(t, c, response)) return G_SOURCE_CONTINUE;
    c->sent = TRUE;
    g_clear_pointer(&t->line_command_path, g_free);
    set_status(t, _("Line command submitted; inspect tio response (hardware state unknown)"));
    return G_SOURCE_CONTINUE; /* release the input reservation on the next tick */
}
static gboolean safe_path(const char *path)
{
    if (!path || strlen(path) >= 1000 || *path != '/') return FALSE;
    for (const char *p = path; *p; ++p)
        if (!g_ascii_isalnum(*p) && !strchr("/_-.", *p)) return FALSE;
    return TRUE;
}
static void script_remove(gpointer data)
{ gchar *path = data; if (path) { g_unlink(path); g_free(path); } }
static void prepare_script(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source; (void)cancel;
    const char *script = data;
    g_autofree gchar *directory = g_build_filename(g_get_user_runtime_dir(), "tio-gui", NULL);
    g_autofree gchar *uuid = NULL, *name = NULL;
    int fd = -1, error = EACCES; struct stat info;
    if (!safe_path(directory) || g_mkdir_with_parents(directory, 0700)) goto failed;
    int dir = open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) { error = errno; goto failed; }
    if (fstat(dir, &info) || info.st_uid != getuid() || (info.st_mode & 077)) { close(dir); goto failed; }
    uuid = g_uuid_string_random(); name = g_strdup_printf("line-%s", uuid);
    fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    error = errno; close(dir);
    if (fd < 0) goto failed;
    gchar *path = g_build_filename(directory, name, NULL);
    gsize length = strlen(script); ssize_t count;
    do { count = write(fd, script, length); } while (count < 0 && errno == EINTR);
    error = count < 0 ? errno : EIO;
    gboolean ok = count == (ssize_t)length;
    if (ok && fchmod(fd, 0400)) { error = errno; ok = FALSE; }
    if (close(fd) != 0) { error = errno; ok = FALSE; }
    if (!ok) { script_remove(path); goto failed; }
    g_task_return_pointer(task, path, script_remove); return;
failed:
    g_task_return_new_error(task, G_IO_ERROR, g_io_error_from_errno(error), "Cannot prepare local line script: %s", g_strerror(error));
}
static void script_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; Command *c = data;
    g_autoptr(GtkWidget) host = g_weak_ref_get(&c->host); TioTab *t = host ? resolve(host) : NULL;
    g_autoptr(GError) error = NULL; gchar *path = g_task_propagate_pointer(G_TASK(result), &error);
    if (!t || !manual_current(t, c) || g_object_get_data(G_OBJECT(host), "line-preparing") != c) {
        script_remove(path); command_free(c); return;
    }
    g_object_set_data(G_OBJECT(host), "line-preparing", NULL);
    if (!path) { set_status(t, error->message); command_free(c); return; }
    /* Recheck all competing producers after asynchronous filesystem work. */
    if (busy(t) || (c->line == 1 && (!g_strcmp0(t->config.flow, "hard") || t->config.rs485))) { script_remove(path); set_status(t, _("Stop pending sends before controlling serial lines")); command_free(c); return; }
    if (!t->line_script_paths) t->line_script_paths = g_ptr_array_new_with_free_func(g_free);
    if (t->line_script_paths->len >= 1024) {
        script_remove(path); set_status(t, _("Reconnect before issuing more line commands")); command_free(c); return;
    }
    g_ptr_array_add(t->line_script_paths, path); c->path = g_strdup(path);
    t->line_command_path = g_strdup(path);
    vte_terminal_get_cursor_position(t->terminal, &c->column, &c->row);
    c->timer = g_timeout_add_full(G_PRIORITY_DEFAULT, 50, manual_prompt, c, command_free);
    t->line_command_timer = c->timer;
    vte_terminal_set_input_enabled(t->terminal, FALSE);
    if (cli_write(t, c, "\x14" "r"))
        set_status(t, _("Manual tio command: waiting for filename prompt; hardware state unknown"));
    tio_composer_refresh(host);
}
static void manual(TioTab *t, guint line, guint operation)
{
    publish(t, 0, 0);
    if (operation == 2 || line == 2) {
        const char *bytes = line == 2 ? "\x14" "b" : line == 0 ? "\x14" "p0" : "\x14" "p1";
        Command *c = command_new(t);
        c->timer = g_timeout_add_full(G_PRIORITY_DEFAULT, line == 2 ? 500 : MIN(t->config.line_pulse_ms, 10000u) + 100,
                                     manual_prompt, c, command_free);
        t->line_command_timer = c->timer; vte_terminal_set_input_enabled(t->terminal, FALSE);
        if (cli_write(t, c, bytes)) { c->sent = TRUE;
            set_status(t, _("Manual tio command submitted; inspect tio response (hardware state unknown)")); }
        tio_composer_refresh(t->content); return;
    }
    Command *c = command_new(t); c->line = line;
    g_object_set_data(G_OBJECT(t->content), "line-preparing", c);
    g_autofree gchar *script = tio_line_script(line, operation == 1);
    g_autoptr(GTask) task = g_task_new(NULL, NULL, script_ready, c);
    g_task_set_task_data(task, g_steal_pointer(&script), g_free);
    g_task_run_in_thread(task, prepare_script);
    set_status(t, _("Preparing manual tio command; use only at normal tio input, never another CLI prompt"));
}
void desktop_instrument_line_command(GtkButton *button, gpointer data)
{
    TioTab *t = data;
    if (!connected(t)) { set_status(t, _("Connect before controlling serial lines")); return; }
    if (busy(t)) { set_status(t, _("Stop pending sends before controlling serial lines")); return; }
    const char *action = g_object_get_data(G_OBJECT(button), "line-action");
    const char *actions[] = {"dtr-low", "dtr-high", "dtr-pulse", "rts-low", "rts-high", "rts-pulse", "break"};
    guint index;
    for (index = 0; index < G_N_ELEMENTS(actions); ++index) if (!g_strcmp0(action, actions[index])) break;
    if (index == G_N_ELEMENTS(actions)) { set_status(t, _("Unknown serial line action")); return; }
    guint line = index / 3, operation = index % 3;
    if (line == 1 && (!g_strcmp0(t->config.flow, "hard") || t->config.rs485)) {
        set_status(t, _("Manual RTS is unavailable with hardware flow control or RS-485")); return;
    }
    Modem *m = modem(t);
    if (!desktop_instrument_lines_current(t)) {
        desktop_instrument_lines_cancel(t); m->generation = t->connection_generation; m->pid = t->child_pid;
        g_free(m->device); m->device = g_strdup(t->observed_device); m->start = process_start(t->child_pid);
        m->have_tty = m->device && !stat(m->device, &m->tty) && S_ISCHR(m->tty.st_mode);
    }
    if (m->start && process_start(t->child_pid) != m->start) {
        failure(t, _("Serial child identity changed; reconnect before controlling lines"), ESTALE); return;
    }
    int fd = borrow(t), bits = 0, error = errno;
    gboolean main = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "instrument-main"));
    if (fd < 0) {
        if (!main) manual(t, line, operation);
        else failure(t, _("Cannot access this tio session's serial handle; use an explicit advanced action"), error);
        return;
    }
    if (line < 2 && !read_lines(t, fd, &bits)) {
        error = errno; close(fd);
        if (!main) manual(t, line, operation); else failure(t, _("Serial modem state unavailable"), error);
        return;
    }
    int bit = 0;
#if defined(TIOCM_DTR) && defined(TIOCM_RTS)
    if (line < 2) bit = line == 0 ? TIOCM_DTR : TIOCM_RTS;
#endif
    int original = bits;
    gboolean ok = FALSE;
#if defined(TIOCSBRK) && defined(TIOCCBRK)
    if (line == 2) ok = ioctl(fd, TIOCSBRK) == 0;
#endif
    gboolean asserted = main ? operation == 1 : operation == 0;
    if (bit) ok = set_bit(fd, bit, operation == 2 ? !(bits & bit) : asserted);
    error = errno;
    if (ok && bit && operation == 2) {
        gboolean read = read_lines(t, fd, &bits);
        error = read ? EIO : errno;
        ok = read && !!(bits & bit) != !!(original & bit);
        if (!ok) {
            /* An unconfirmed pulse is immediately restored on this same fd. */
            gboolean reset = set_bit(fd, bit, (original & bit) != 0);
            reset = reset && read_lines(t, fd, &bits) && !!(bits & bit) == !!(original & bit);
            failure(t, reset ? _("Serial pulse readback failed; original state restored") :
                _("Serial pulse readback and reset failed; inspect the adapter"), error ? error : EIO);
            close(fd); return;
        }
    }
    if (ok && line == 2 && t->capture) {
        const char *message = "Break asserted (driver acknowledged; electrical level not measured)";
        tio_capture_record(t->capture, TIO_CAPTURE_LINES, (const guint8 *)message, strlen(message), g_get_monotonic_time());
    }
    if (ok && (line == 2 || operation == 2)) {
        Command *c = command_new(t); c->pulse = TRUE; c->bit = bit; c->restore = original & bit;
        c->timer = g_timeout_add_full(G_PRIORITY_DEFAULT, line == 2 ? 250 : MAX(1u, MIN(t->config.line_pulse_ms, 10000u)),
                                     pulse_done, c, command_free);
        t->line_command_timer = c->timer;
        set_status(t, _("Serial pulse active; waiting for reset"));
    } else if (ok) {
        gboolean read = read_lines(t, fd, &bits); error = read ? EIO : errno;
        ok = read && !!(bits & bit) == asserted;
        if (ok) set_status(t, _("Driver-reported asserted state confirmed (electrical level not measured)"));
        else failure(t, _("Serial line readback failed or differs"), error ? error : EIO);
    } else failure(t, _("Serial line ioctl failed"), error ? error : ENOTSUP);
    close(fd); m->next_read = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    tio_composer_refresh(t->content);
}
