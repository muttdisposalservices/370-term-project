/* ctld's Unix domain socket framing (src/ctl/sock.c, CtldOutline.md §4). Uses
 * real AF_UNIX sockets under a fresh mkdtemp directory ($TMPDIR or /tmp),
 * removed before exit -- same convention as test_storelog.c. The test plays
 * "ui": it connects(), send()s and recv()s with plain blocking sockets
 * while driving sock_server_* directly, the way main.c's poll loop would. */
#define _DEFAULT_SOURCE

#include "test.h"
#include "sock.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static char g_dir[PATH_MAX];

static const char *path_of(const char *name) {
    static char p[PATH_MAX + 64];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    return p;
}

/* sock_server_close() deliberately leaves the socket file behind (sock.h:
 * "the next sock_server_open() does that", matching this project's shm
 * segments outliving a process) -- every test below leaves one, so sweep
 * them before rmdir(), same as test_storelog.c's clear_dir(). */
static void clear_dir(void) {
    DIR *d = opendir(g_dir);
    struct dirent *e;

    TEST_CHECK(d != NULL);
    if (!d)
        return;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        TEST_EQ(unlinkat(dirfd(d), e->d_name, 0), 0);
    }
    TEST_EQ(closedir(d), 0);
}

/* strncpy here would trigger -Wstringop-truncation (it can't guarantee
 * NUL-termination when path is >= sizeof(sun_path)) -- same reasoning as
 * sock.c's own length-checked memcpy. Every path this test builds is well
 * under the limit, so the check is just a TEST_CHECK, not a real path. */
static void set_sun_path(struct sockaddr_un *addr, const char *path) {
    size_t len = strlen(path);

    TEST_CHECK(len < sizeof(addr->sun_path));
    memset(addr, 0, sizeof *addr);
    addr->sun_family = AF_UNIX;
    memcpy(addr->sun_path, path, len + 1);
}

/* A plain blocking AF_UNIX client, playing "ui". */
static int connect_client(const char *path) {
    struct sockaddr_un addr;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);

    if (fd < 0)
        return -1;
    set_sun_path(&addr, path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void send_all(int fd, const char *s) {
    size_t len = strlen(s);
    ssize_t w = send(fd, s, len, 0);
    TEST_EQ((size_t)w, len);
}

/* Calls sock_server_service repeatedly (bounded, so a real bug can't hang
 * the suite) until it returns something other than 0 -- covers data that
 * arrives in more than one read() without the test caring how the kernel
 * happened to chunk it. */
static int drain_until(struct sock_server *srv, size_t idx, char *line, size_t bufsz) {
    for (int tries = 0; tries < 1000; tries++) {
        int r = sock_server_service(srv, idx, line, bufsz);
        if (r != 0)
            return r;
    }
    return 0;
}

/* --- open/close --- */

static void test_open_args(void) {
    struct sock_server srv;
    char toolong[200];

    TEST_EQ(sock_server_open(NULL, path_of("a.sock")), -EINVAL);
    TEST_EQ(sock_server_open(&srv, NULL), -EINVAL);
    TEST_EQ(sock_server_open(&srv, ""), -EINVAL);

    memset(toolong, 'x', sizeof toolong - 1);
    toolong[sizeof toolong - 1] = '\0';
    TEST_EQ(sock_server_open(&srv, toolong), -EINVAL);
}

static void test_open_mode_and_close(void) {
    struct sock_server srv;
    struct stat st;
    const char *path = path_of("mode.sock");
    mode_t old = umask(077);

    TEST_EQ(sock_server_open(&srv, path), 0);
    umask(old);
    TEST_CHECK(srv.listening);
    TEST_CHECK(srv.listen_fd >= 0);
    TEST_EQ(stat(path, &st), 0);
    TEST_CHECK(S_ISSOCK(st.st_mode));
    TEST_EQ(st.st_mode & 0777u, 0600u);

    sock_server_close(&srv);
    TEST_CHECK(!srv.listening);

    /* Safe to close again (zeroed/already-closed). */
    sock_server_close(&srv);
    sock_server_close(NULL);
}

static void test_open_replaces_stale_path(void) {
    struct sock_server srv;
    const char *path = path_of("stale.sock");
    FILE *f = fopen(path, "w");

    TEST_CHECK(f != NULL);
    if (f)
        fclose(f);

    TEST_EQ(sock_server_open(&srv, path), 0);
    sock_server_close(&srv);
    unlink(path);
}

/* --- accept / poll_fds layout --- */

static void test_poll_fds_null_and_unopened(void) {
    struct pollfd pfds[SOCK_POLL_FDS];
    struct sock_server zeroed = {0};

    TEST_EQ(sock_server_poll_fds(NULL, pfds), (size_t)SOCK_POLL_FDS);
    for (size_t i = 0; i < SOCK_POLL_FDS; i++) {
        TEST_EQ(pfds[i].fd, -1);
        TEST_EQ(pfds[i].events, 0);
    }

    /* A zeroed-but-never-opened server: not listening, no clients. */
    TEST_EQ(sock_server_poll_fds(&zeroed, pfds), (size_t)SOCK_POLL_FDS);
    TEST_EQ(pfds[0].fd, -1);
    for (size_t i = 1; i < SOCK_POLL_FDS; i++)
        TEST_EQ(pfds[i].fd, -1);
}

static void test_accept_fills_slot_and_poll_fds_tracks_it(void) {
    struct sock_server srv;
    struct pollfd pfds[SOCK_POLL_FDS];
    const char *path = path_of("accept.sock");
    int client;

    TEST_EQ(sock_server_open(&srv, path), 0);
    sock_server_poll_fds(&srv, pfds);
    TEST_EQ(pfds[0].fd, srv.listen_fd);
    TEST_EQ(pfds[0].events, POLLIN);
    for (size_t i = 0; i < SOCK_MAX_CLIENTS; i++)
        TEST_EQ(pfds[1 + i].fd, -1);

    client = connect_client(path);
    TEST_CHECK(client >= 0);
    sock_server_accept(&srv);

    sock_server_poll_fds(&srv, pfds);
    int found = 0;
    for (size_t i = 0; i < SOCK_MAX_CLIENTS; i++) {
        if (pfds[1 + i].fd != -1) {
            found++;
            TEST_EQ(pfds[1 + i].events, POLLIN); /* no reply queued yet */
        }
    }
    TEST_EQ(found, 1);

    close(client);
    sock_server_close(&srv);
}

static void test_max_clients_refused(void) {
    struct sock_server srv;
    const char *path = path_of("maxclients.sock");
    int clients[SOCK_MAX_CLIENTS + 1];

    TEST_EQ(sock_server_open(&srv, path), 0);

    for (size_t i = 0; i < SOCK_MAX_CLIENTS; i++) {
        clients[i] = connect_client(path);
        TEST_CHECK(clients[i] >= 0);
    }
    sock_server_accept(&srv);

    struct pollfd pfds[SOCK_POLL_FDS];
    sock_server_poll_fds(&srv, pfds);
    size_t live = 0;
    for (size_t i = 0; i < SOCK_MAX_CLIENTS; i++)
        if (pfds[1 + i].fd != -1)
            live++;
    TEST_EQ(live, (size_t)SOCK_MAX_CLIENTS);

    /* One more connection: accepted at the listen() backlog level, then
     * immediately closed by sock_server_accept (no free slot) rather than
     * left to jam the backlog. */
    clients[SOCK_MAX_CLIENTS] = connect_client(path);
    TEST_CHECK(clients[SOCK_MAX_CLIENTS] >= 0);
    sock_server_accept(&srv);

    char buf[8];
    ssize_t r = recv(clients[SOCK_MAX_CLIENTS], buf, sizeof buf, 0);
    TEST_EQ(r, 0); /* EOF: the server closed its end */

    for (size_t i = 0; i <= SOCK_MAX_CLIENTS; i++)
        close(clients[i]);
    sock_server_close(&srv);
}

/* --- service: line framing --- */

static void test_roundtrip_one_line(void) {
    struct sock_server srv;
    const char *path = path_of("rt.sock");
    char line[SOCK_LINE_MAX];
    char buf[64];
    int client;

    TEST_EQ(sock_server_open(&srv, path), 0);
    client = connect_client(path);
    TEST_CHECK(client >= 0);
    sock_server_accept(&srv);

    send_all(client, "HELLO\n");
    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "HELLO") == 0);

    TEST_EQ(sock_server_reply(&srv, 0, "WORLD"), 0);
    ssize_t r = recv(client, buf, sizeof buf, 0);
    TEST_CHECK(r > 0);
    if (r > 0) {
        buf[r] = '\0';
        TEST_CHECK(strcmp(buf, "WORLD\n") == 0);
    }

    close(client);
    sock_server_close(&srv);
}

static void test_cr_stripped(void) {
    struct sock_server srv;
    const char *path = path_of("cr.sock");
    char line[SOCK_LINE_MAX];
    int client;

    TEST_EQ(sock_server_open(&srv, path), 0);
    client = connect_client(path);
    sock_server_accept(&srv);

    send_all(client, "PING\r\n");
    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "PING") == 0);

    close(client);
    sock_server_close(&srv);
}

static void test_partial_line_then_complete(void) {
    struct sock_server srv;
    const char *path = path_of("partial.sock");
    char line[SOCK_LINE_MAX];
    int client;

    TEST_EQ(sock_server_open(&srv, path), 0);
    client = connect_client(path);
    sock_server_accept(&srv);

    send_all(client, "AB");
    /* No '\n' yet: nothing complete, however many times we poll. */
    for (int i = 0; i < 20; i++)
        TEST_EQ(sock_server_service(&srv, 0, line, sizeof line), 0);

    send_all(client, "CD\n");
    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "ABCD") == 0);

    close(client);
    sock_server_close(&srv);
}

static void test_multiple_lines_one_read(void) {
    struct sock_server srv;
    const char *path = path_of("multi.sock");
    char line[SOCK_LINE_MAX];
    int client;

    TEST_EQ(sock_server_open(&srv, path), 0);
    client = connect_client(path);
    sock_server_accept(&srv);

    send_all(client, "A\nB\nC\n");

    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "A") == 0);
    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "B") == 0);
    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "C") == 0);
    /* All three were already in our buffer: no more without new data. */
    TEST_EQ(sock_server_service(&srv, 0, line, sizeof line), 0);

    close(client);
    sock_server_close(&srv);
}

static void test_overlong_line_closes(void) {
    struct sock_server srv;
    const char *path = path_of("overlong.sock");
    char line[SOCK_LINE_MAX];
    char fill[SOCK_LINE_MAX];
    int client;

    TEST_EQ(sock_server_open(&srv, path), 0);
    client = connect_client(path);
    sock_server_accept(&srv);

    /* SOCK_LINE_MAX bytes, no '\n': fills the input buffer with no
     * complete line possible, which is a protocol violation. */
    memset(fill, 'x', sizeof fill);
    ssize_t w = send(client, fill, sizeof fill, 0);
    TEST_EQ((size_t)w, sizeof fill);

    TEST_EQ(drain_until(&srv, 0, line, sizeof line), -1);

    /* The slot is freed: a fresh client can take it. */
    close(client);
    int client2 = connect_client(path);
    TEST_CHECK(client2 >= 0);
    sock_server_accept(&srv);
    send_all(client2, "OK\n");
    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "OK") == 0);

    close(client2);
    sock_server_close(&srv);
}

static void test_eof_closes(void) {
    struct sock_server srv;
    const char *path = path_of("eof.sock");
    char line[SOCK_LINE_MAX];
    int client;

    TEST_EQ(sock_server_open(&srv, path), 0);
    client = connect_client(path);
    sock_server_accept(&srv);

    close(client);
    TEST_EQ(sock_server_service(&srv, 0, line, sizeof line), -1);

    sock_server_close(&srv);
}

static void test_service_bad_args(void) {
    struct sock_server srv;
    const char *path = path_of("badargs.sock");
    char line[SOCK_LINE_MAX];

    TEST_EQ(sock_server_open(&srv, path), 0);

    TEST_EQ(sock_server_service(NULL, 0, line, sizeof line), -1);
    TEST_EQ(sock_server_service(&srv, SOCK_MAX_CLIENTS, line, sizeof line), -1);
    TEST_EQ(sock_server_service(&srv, 0, NULL, sizeof line), -1);
    TEST_EQ(sock_server_service(&srv, 0, line, 0), -1);
    /* Slot 0 isn't in_use: nobody connected. */
    TEST_EQ(sock_server_service(&srv, 0, line, sizeof line), -1);

    sock_server_close(&srv);
}

/* --- reply --- */

static void test_reply_bad_args(void) {
    struct sock_server srv;
    const char *path = path_of("replyargs.sock");

    TEST_EQ(sock_server_open(&srv, path), 0);

    TEST_EQ(sock_server_reply(NULL, 0, "x"), -EINVAL);
    TEST_EQ(sock_server_reply(&srv, SOCK_MAX_CLIENTS, "x"), -EINVAL);
    TEST_EQ(sock_server_reply(&srv, 0, NULL), -EINVAL);
    /* Slot 0 isn't in_use: nobody connected. */
    TEST_EQ(sock_server_reply(&srv, 0, "x"), -EINVAL);

    sock_server_close(&srv);
}

static void test_reply_too_long_rejected(void) {
    struct sock_server srv;
    const char *path = path_of("replylong.sock");
    char msg[SOCK_LINE_MAX];
    int client;

    TEST_EQ(sock_server_open(&srv, path), 0);
    client = connect_client(path);
    sock_server_accept(&srv);

    /* Exactly at the boundary: len + 1 (for the appended '\n') must stay
     * under sizeof(out) == SOCK_LINE_MAX. */
    memset(msg, 'y', sizeof msg - 1);
    msg[sizeof msg - 1] = '\0'; /* strlen == SOCK_LINE_MAX - 1: +1 == SOCK_LINE_MAX, rejected */
    TEST_EQ(sock_server_reply(&srv, 0, msg), -EINVAL);

    msg[sizeof msg - 2] = '\0'; /* one shorter: fits exactly */
    TEST_EQ(sock_server_reply(&srv, 0, msg), 0);

    close(client);
    sock_server_close(&srv);
}

/* A reply that hasn't fully flushed must be left alone, not overwritten,
 * by a second call -- sock_server_reply's documented precondition ("expects
 * idx's queue to be empty") is enforced, not just assumed. */
static void test_pending_reply_rejected_without_corrupting(void) {
    struct sock_server srv;
    const char *path = path_of("pending.sock");
    struct sockaddr_un addr;
    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
    static char filler[SOCK_LINE_MAX - 1];
    static char buf[SOCK_LINE_MAX * 128 + 1];
    int client, rcvbuf = 1024, pending = 0, rc;
    ssize_t total = 0, r;

    TEST_EQ(sock_server_open(&srv, path), 0);

    client = socket(AF_UNIX, SOCK_STREAM, 0);
    TEST_CHECK(client >= 0);
    /* Shrinks how much the server can push before send() sees EAGAIN --
     * for AF_UNIX stream sockets the limit is the peer's (here: the
     * client's) receive buffer, not the sender's own. */
    TEST_EQ(setsockopt(client, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf), 0);
    TEST_EQ(setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv), 0);
    set_sun_path(&addr, path);
    TEST_EQ(connect(client, (struct sockaddr *)&addr, sizeof addr), 0);
    sock_server_accept(&srv);

    memset(filler, 'f', sizeof filler - 1);
    filler[sizeof filler - 1] = '\0';

    for (int i = 0; i < 200 && !pending; i++) {
        rc = sock_server_reply(&srv, 0, filler);
        TEST_CHECK(rc == 0 || rc == 1);
        if (rc == 1)
            pending = 1;
    }
    TEST_CHECK(pending);

    /* Rejected outright -- never merged, never silently swapped in. */
    TEST_EQ(sock_server_reply(&srv, 0, "SHOULD_NOT_APPEAR"), -EINVAL);

    /* Whatever the client actually received must never contain it. */
    while (total < (ssize_t)sizeof buf - 1) {
        r = recv(client, buf + total, sizeof buf - 1 - (size_t)total, 0);
        if (r <= 0)
            break;
        total += r;
    }
    buf[total] = '\0';
    TEST_CHECK(total > 0);
    TEST_CHECK(strstr(buf, "SHOULD_NOT_APPEAR") == NULL);

    close(client);
    sock_server_close(&srv);
}

/* A client that vanishes before reading its reply makes the server's next
 * write() come back EPIPE. A plain write() (not send()+MSG_NOSIGNAL) would
 * also raise SIGPIPE, whose default action terminates the whole process --
 * over one disconnected ui, which is exactly the bug sock.c must not have. */
static void test_write_after_peer_close_is_safe(void) {
    struct sock_server srv;
    const char *path = path_of("sigpipe.sock");
    char line[SOCK_LINE_MAX];
    int client, client2;

    TEST_EQ(sock_server_open(&srv, path), 0);
    client = connect_client(path);
    TEST_CHECK(client >= 0);
    sock_server_accept(&srv);

    send_all(client, "REQ\n");
    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "REQ") == 0);

    close(client); /* gone before ever reading the reply */
    TEST_EQ(sock_server_reply(&srv, 0, "REPLY"), -1);
    /* Reaching this line at all is the point: no SIGPIPE took the process
     * down on the way here. */

    /* The slot is freed and reusable after the close. */
    client2 = connect_client(path);
    TEST_CHECK(client2 >= 0);
    sock_server_accept(&srv);
    send_all(client2, "OK\n");
    TEST_EQ(drain_until(&srv, 0, line, sizeof line), 1);
    TEST_CHECK(strcmp(line, "OK") == 0);

    close(client2);
    sock_server_close(&srv);
}

int main(void) {
    const char *tmp = getenv("TMPDIR");

    snprintf(g_dir, sizeof g_dir, "%s/sock-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(g_dir)) {
        perror("mkdtemp");
        return 1;
    }

    test_open_args();
    test_open_mode_and_close();
    test_open_replaces_stale_path();
    test_poll_fds_null_and_unopened();
    test_accept_fills_slot_and_poll_fds_tracks_it();
    test_max_clients_refused();
    test_roundtrip_one_line();
    test_cr_stripped();
    test_partial_line_then_complete();
    test_multiple_lines_one_read();
    test_overlong_line_closes();
    test_eof_closes();
    test_service_bad_args();
    test_reply_bad_args();
    test_reply_too_long_rejected();
    test_pending_reply_rejected_without_corrupting();
    test_write_after_peer_close_is_safe();

    clear_dir();
    if (rmdir(g_dir) != 0) {
        perror("rmdir");
        TEST_CHECK(0);
    }
    return test_failures();
}
