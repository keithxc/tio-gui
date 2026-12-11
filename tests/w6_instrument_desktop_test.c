/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
/* Deterministic virtual driver ack on a real child-owned tty. Only pidfd_getfd
 * is substituted (CI ptrace policy often forbids it); fd discovery, identity,
 * CLOEXEC checks, readback and adapter lifecycle are production code. */
#include "../src/desktop_internal.h"
#include <fcntl.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <termios.h>
#ifdef __linux__
#include <sys/syscall.h>
static long modem_syscall(long number, ...);
static int modem_ioctl(int fd, unsigned long request, ...);
static int modem_open(const char *path, int flags, ...);
#define syscall modem_syscall
#define ioctl modem_ioctl
#define open modem_open
#include "../src/desktop_instrument_lines.c"
#undef syscall
#undef ioctl
#undef open

static int serial_fd, master_fd, stop_fd, control_peer, bits, break_on;
static GPid child;
static gboolean denied, occupied, bad_readback, changed_bits;
static guint writes, duplicates, probes, mutations, serial_opens;
static gchar *sent, *last_status, *serial_path;
static GArray *copies;
static long modem_syscall(long number, ...)
{
    va_list args; va_start(args, number);
    long result = -1;
#if defined(SYS_pidfd_open) && defined(SYS_pidfd_getfd)
    if (number == SYS_pidfd_open) {
        int pid = va_arg(args, int); int flags = va_arg(args, int);
        g_assert_cmpint(pid, ==, child); ++probes;
        result = syscall(number, pid, flags);
    } else if (number == SYS_pidfd_getfd) {
        int pidfd = va_arg(args, int), remote = va_arg(args, int);
        int flags = va_arg(args, int); (void)pidfd; g_assert_cmpint(flags, ==, 0);
        g_assert_cmpint(remote, ==, serial_fd);
        if (denied) errno = EPERM;
        else {
            result = dup(serial_fd); int copy = (int)result;
            g_array_append_val(copies, copy); ++duplicates;
        }
    } else errno = ENOSYS;
#else
    (void)number; errno = ENOSYS;
#endif
    va_end(args); return result;
}
static int modem_open(const char *path, int flags, ...)
{
    if (!g_strcmp0(path, serial_path)) ++serial_opens;
    /* Production only opens a local runtime directory, never the tty. */
    return open(path, flags);
}
static int modem_ioctl(int fd, unsigned long request, ...)
{
    va_list args; va_start(args, request);
    void *argument = request == TIOCSBRK || request == TIOCCBRK ? NULL : va_arg(args, void *);
    va_end(args);
    if (request == TIOCGPTN) return ioctl(fd, request, argument);
    struct stat a, b; g_assert_cmpint(fstat(fd, &a), ==, 0); g_assert_cmpint(fstat(serial_fd, &b), ==, 0);
    g_assert_true(same_tty(&a, &b));
    g_assert_cmpint(fcntl(fd, F_GETFD) & FD_CLOEXEC, !=, 0);
    if (request == TIOCMGET) { *(int *)argument = bits ^ (bad_readback && changed_bits ? TIOCM_DTR : 0); return 0; }
    if (request == TIOCMBIS) { bits |= *(int *)argument; ++mutations; changed_bits = TRUE; return 0; }
    if (request == TIOCMBIC) { bits &= ~*(int *)argument; ++mutations; changed_bits = TRUE; return 0; }
    if (request == TIOCSBRK) { break_on = 1; ++mutations; return 0; }
    if (request == TIOCCBRK) { break_on = 0; ++mutations; return 0; }
    g_assert_not_reached(); return -1;
}
const char *ui_translate(const char *id) { return id; }
void set_status(TioTab *tab, const char *text)
{ (void)tab; g_free(last_status); last_status = g_strdup(text); }
void send_bytes(TioTab *tab, const char *text, gsize length)
{ (void)tab; g_free(sent); sent = g_strndup(text, length); ++writes; }
gboolean tio_transfer_active(const TioTransfer *t) { (void)t; return occupied; }
gboolean tio_sequence_runner_active(const TioSequenceRunner *r) { (void)r; return FALSE; }
gboolean tio_composer_active(GtkWidget *host) { (void)host; return FALSE; }
void tio_composer_refresh(GtkWidget *host) { (void)host; }
static void drain(guint ms)
{
    gint64 until = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < until) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
}
static guint supported(TioTab *t)
{ return GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(t->content), "lines-supported")); }
static guint high(TioTab *t)
{ return GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(t->content), "lines-high")); }
static void no_leak(void)
{
    char byte;
    g_assert_cmpint(read(master_fd, &byte, 1), ==, -1); g_assert_cmpint(errno, ==, EAGAIN);
    g_assert_cmpuint(serial_opens, ==, 0);
    for (guint i = 0; i < copies->len; ++i) {
        int fd = g_array_index(copies, int, i);
        struct stat a, b;
        if (fstat(fd, &a) == 0) {
            g_assert_cmpint(fstat(serial_fd, &b), ==, 0);
            g_assert_false(same_tty(&a, &b)); /* unrelated fd number reuse is fine */
        } else g_assert_cmpint(errno, ==, EBADF);
    }
}
static void init(TioTab *t)
{
    memset(t, 0, sizeof *t); copies = g_array_new(FALSE, FALSE, sizeof(int));
    denied = occupied = bad_readback = changed_bits = FALSE;
    writes = duplicates = probes = mutations = serial_opens = 0; bits = TIOCM_RTS | TIOCM_DSR | 0x1000; break_on = 0;
    master_fd = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
    g_assert_cmpint(master_fd, >=, 0); g_assert_cmpint(grantpt(master_fd), ==, 0); g_assert_cmpint(unlockpt(master_fd), ==, 0);
    serial_path = g_strdup(ptsname(master_fd)); serial_fd = open(serial_path, O_RDWR | O_NOCTTY | O_CLOEXEC);
    g_assert_cmpint(serial_fd, >, 2);
    int pipefd[2]; g_assert_cmpint(pipe(pipefd), ==, 0);
    child = fork(); g_assert_cmpint(child, >=, 0);
    if (!child) { close(pipefd[1]); close(master_fd); char stop; (void)read(pipefd[0], &stop, 1); _exit(0); }
    close(pipefd[0]); stop_fd = pipefd[1];
    t->content = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    t->terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    g_autoptr(VtePty) pty = vte_pty_new_sync(VTE_PTY_DEFAULT, NULL, NULL);
    g_assert_nonnull(pty);
    control_peer = open(ptsname(vte_pty_get_fd(pty)), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    g_assert_cmpint(control_peer, >=, 0);
    struct termios raw; g_assert_cmpint(tcgetattr(control_peer, &raw), ==, 0);
    cfmakeraw(&raw); g_assert_cmpint(tcsetattr(control_peer, TCSANOW, &raw), ==, 0);
    vte_terminal_set_pty(t->terminal, pty);
    t->child_pid = child; t->observed_connected = TRUE; t->observed_device = g_strdup(serial_path);
    t->config.flow = g_strdup("none"); t->config.line_pulse_ms = 5;
    g_object_set_data(G_OBJECT(t->content), "instrument-tab", t);
}
static void cleanup(TioTab *t)
{
    desktop_instrument_lines_cancel(t);
    t->close_requested = TRUE; g_object_set_data(G_OBJECT(t->content), "instrument-tab", NULL);
    g_object_unref(t->content); g_object_unref(t->terminal);
    if (t->line_script_paths) {
        for (guint i = 0; i < t->line_script_paths->len; ++i) g_unlink(g_ptr_array_index(t->line_script_paths, i));
        g_ptr_array_unref(t->line_script_paths);
    }
    g_free(t->config.flow); g_free(t->observed_device);
    close(stop_fd); int status; g_assert_cmpint(waitpid(child, &status, 0), ==, child);
    close(control_peer); close(serial_fd); close(master_fd); g_free(serial_path); serial_path = NULL; g_array_unref(copies);
}
static void control(TioTab *t, const char *id, gboolean main)
{
    GtkWidget *b = g_object_ref_sink(gtk_button_new()); g_object_set_data(G_OBJECT(b), "line-action", (gpointer)id);
    g_object_set_data(G_OBJECT(b), "instrument-main", GINT_TO_POINTER(main));
    desktop_instrument_line_command(GTK_BUTTON(b), t); g_object_unref(b);
}
static void hardware(void)
{
    TioTab t; init(&t); desktop_instrument_lines_tick(&t);
    g_assert_cmpuint(supported(&t), ==, 63); g_assert_cmpuint(high(&t), ==, 53); g_assert_cmpuint(writes, ==, 0);
    guint before = probes;
    for (guint i = 0; i < 100; ++i) desktop_instrument_lines_tick(&t);
    g_assert_cmpuint(probes, ==, before); /* idle throttling */
    control(&t, "dtr-high", FALSE); g_assert_cmpint(bits, ==, TIOCM_RTS | TIOCM_DSR | 0x1000);
    control(&t, "dtr-low", FALSE); g_assert_cmpint(bits, ==, TIOCM_DTR | TIOCM_RTS | TIOCM_DSR | 0x1000);
    control(&t, "dtr-low", FALSE); g_assert_cmpuint(mutations, ==, 3); /* explicit same-value request still acknowledged */
    control(&t, "rts-high", FALSE); g_assert_cmpint(bits & TIOCM_RTS, ==, 0);
    control(&t, "dtr-pulse", TRUE); g_assert_cmpint(bits & TIOCM_DTR, ==, 0);
    drain(30); g_assert_cmpint(bits & TIOCM_DTR, ==, TIOCM_DTR); g_assert_cmpuint(t.line_command_timer, ==, 0);
    control(&t, "break", TRUE); g_assert_cmpint(break_on, ==, 1);
    desktop_instrument_lines_cancel(&t); g_assert_cmpint(break_on, ==, 0);
    g_assert_cmpuint(writes, ==, 0); g_assert_cmpuint(duplicates, >, 0); no_leak(); cleanup(&t);
}
static void denial_busy_stale(void)
{
    TioTab t; init(&t); denied = TRUE; desktop_instrument_lines_tick(&t);
    g_assert_cmpuint(supported(&t), ==, 0); guint before = probes;
    for (guint i = 0; i < 100; ++i) desktop_instrument_lines_tick(&t);
    g_assert_cmpuint(probes, ==, before);
    /* Device-provided text cannot turn unknown state into evidence. */
    vte_terminal_feed(t.terminal, "Line states:\r\n DTR: HIGH\r\n RTS: HIGH\r\n CTS: HIGH\r\n DSR: HIGH\r\n DCD: HIGH\r\n RI : HIGH\r\n", -1);
    drain(20); desktop_instrument_lines_tick(&t); g_assert_cmpuint(supported(&t), ==, 0);
    control(&t, "dtr-high", TRUE); g_assert_cmpuint(writes, ==, 0); g_assert_nonnull(strstr(last_status, "Cannot access"));
    denied = FALSE; control(&t, "dtr-high", TRUE); g_assert_cmpuint(supported(&t), ==, 63);
    occupied = TRUE; before = mutations; control(&t, "break", FALSE); g_assert_cmpuint(mutations, ==, before); occupied = FALSE;
    g_free(t.config.flow); t.config.flow = g_strdup("hard"); control(&t, "rts-low", FALSE); g_assert_cmpuint(mutations, ==, before);
    t.config.rs485 = TRUE; g_free(t.config.flow); t.config.flow = g_strdup("none");
    control(&t, "rts-low", FALSE); g_assert_cmpuint(mutations, ==, before); t.config.rs485 = FALSE;
    /* Readback mismatch clears evidence rather than optimistic publication. */
    bad_readback = TRUE; control(&t, "dtr-low", TRUE); g_assert_cmpuint(supported(&t), ==, 0); bad_readback = FALSE;
    Modem *m = modem(&t); ++m->start; before = duplicates;
    control(&t, "dtr-high", TRUE); g_assert_cmpuint(duplicates, ==, before); g_assert_cmpuint(supported(&t), ==, 0);
    ++t.connection_generation; desktop_instrument_lines_tick(&t); g_assert_cmpuint(supported(&t), ==, 63);
    t.observed_connected = FALSE; desktop_instrument_lines_tick(&t); g_assert_cmpuint(supported(&t), ==, 0);
    g_assert_cmpuint(writes, ==, 0); no_leak(); cleanup(&t);
}
static void peer_command(const char *expected)
{
    char buffer[1200]; ssize_t n = read(control_peer, buffer, sizeof buffer);
    g_assert_cmpint(n, ==, (ssize_t)strlen(expected));
    g_assert_cmpmem(buffer, (gsize)n, expected, strlen(expected));
}
static void manual_lifecycle(void)
{
    TioTab t; init(&t); denied = TRUE;
    control(&t, "dtr-high", FALSE);
    gint64 until = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (!t.line_command_timer && g_get_monotonic_time() < until) drain(1);
    g_assert_cmpuint(t.line_command_timer, >, 0);
    g_assert_false(vte_terminal_get_input_enabled(t.terminal));
    peer_command("\x14" "r"); /* real PTY gets control while widget input is locked */
    g_assert_nonnull(t.line_command_path);
    g_autofree gchar *script = NULL, *path = g_strdup(t.line_command_path);
    g_assert_true(g_file_get_contents(path, &script, NULL, NULL));
    g_assert_cmpstr(script, ==, "local api = tio or _G; api.set{DTR=1}\n");
    control(&t, "rts-low", FALSE);
    const char *prompt = "\r\nEnter file name: ";
    g_assert_cmpint(write(control_peer, prompt, strlen(prompt)), ==, (ssize_t)strlen(prompt));
    until = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (t.line_command_timer && g_get_monotonic_time() < until) drain(1);
    g_assert_cmpuint(t.line_command_timer, ==, 0);
    g_autofree gchar *response = g_strconcat(path, "\r", NULL); peer_command(response);
    g_assert_true(vte_terminal_get_input_enabled(t.terminal));
    g_assert_cmpuint(supported(&t), ==, 0); /* filename handshake is never hardware evidence */
    control(&t, "dtr-low", FALSE);
    until = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (!t.line_command_timer && g_get_monotonic_time() < until) drain(1);
    g_assert_cmpuint(t.line_command_timer, >, 0); peer_command("\x14" "r");
    desktop_instrument_lines_cancel(&t); ++t.connection_generation;
    vte_terminal_feed(t.terminal, prompt, -1); drain(80);
    char byte; g_assert_cmpint(read(control_peer, &byte, 1), ==, -1); g_assert_cmpint(errno, ==, EAGAIN);
    /* Close while filesystem preparation is in flight. */
    control(&t, "dtr-low", FALSE); desktop_instrument_lines_cancel(&t);
    t.close_requested = TRUE; g_object_set_data(G_OBJECT(t.content), "instrument-tab", NULL);
    drain(100); g_assert_cmpuint(writes, ==, 0);
    t.close_requested = FALSE; g_object_set_data(G_OBJECT(t.content), "instrument-tab", &t);
    no_leak(); cleanup(&t);
    TioTab empty = {0}; desktop_instrument_lines_cancel(&empty); /* legacy NULL content */
}
static void main_asserted(void)
{
    TioTab t; init(&t);
    const int masks[] = {TIOCM_DTR, TIOCM_RTS, TIOCM_CTS, TIOCM_DSR, TIOCM_CAR, TIOCM_RI};
    for (guint value = 0; value < 64; ++value) {
        bits = 0x1000;
        for (guint i = 0; i < 6; ++i) if (value & (1u << i)) bits |= masks[i];
        modem(&t)->next_read = 0; desktop_instrument_lines_tick(&t);
        TioCrtLinesState state = desktop_instrument_line_state(&t);
        g_assert_cmpuint(state.supported, ==, 63); g_assert_cmpuint(state.high, ==, value);
    }
    control(&t, "dtr-high", TRUE); g_assert_cmpint(bits & TIOCM_DTR, ==, TIOCM_DTR);
    g_assert_cmpuint(desktop_instrument_line_state(&t).high & 1u, ==, 1);
    control(&t, "dtr-low", TRUE); g_assert_cmpint(bits & TIOCM_DTR, ==, 0);
    control(&t, "rts-high", TRUE); g_assert_cmpint(bits & TIOCM_RTS, ==, TIOCM_RTS);
    control(&t, "rts-low", TRUE); g_assert_cmpint(bits & TIOCM_RTS, ==, 0);
    control(&t, "dtr-high", FALSE); g_assert_cmpint(bits & TIOCM_DTR, ==, 0); /* legacy electrical HIGH */
    g_assert_cmpuint(writes, ==, 0); no_leak(); cleanup(&t);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); if (!gtk_init_check()) return 77;
#if !defined(SYS_pidfd_open) || !defined(SYS_pidfd_getfd)
    return 77;
#endif
    g_test_add_func("/w6/instrument/child-tty-driver-read-write-no-leak", hardware);
    g_test_add_func("/w6/instrument/denial-throttle-busy-flow-stale", denial_busy_stale);
    g_test_add_func("/w6/instrument/explicit-manual-lifecycle", manual_lifecycle);
    g_test_add_func("/w6/instrument/main-driver-asserted", main_asserted);
    int result = g_test_run(); g_free(sent); g_free(last_status); return result;
}
#else
int main(void) { return 77; }
#endif
