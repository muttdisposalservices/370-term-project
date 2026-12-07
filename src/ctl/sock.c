#define _GNU_SOURCE
#include "sock.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

int sock_server_open(struct sock_server *srv, const char *path) {
    struct sockaddr_un addr;
    size_t len;
    int fd, r;

    if (!srv || !path)
        return -EINVAL;
    len = strlen(path);
    if (len == 0 || len >= sizeof(addr.sun_path))
        return -EINVAL;

    memset(srv, 0, sizeof(*srv));
    srv->listen_fd = -1;

    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -errno;

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path, len + 1);

    if (unlink(path) != 0 && errno != ENOENT) {
        r = -errno;
        close(fd);
        return r;
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        r = -errno;
        close(fd);
        return r;
    }
    /* bind()'s own mode is subject to umask; pin it explicitly (F9: the
     * same "mode is a deliberate decision, not whatever umask gives" rule
     * as the shm segments). 0660 group-rw: ui runs as dspui, a member of
     * the dspunit group, and reaches only this socket -- never shm,
     * storelog or eqstore (CtldOutline.md §7). */
    if (chmod(path, 0660) != 0) {
        r = -errno;
        close(fd);
        unlink(path);
        return r;
    }
    if (listen(fd, SOCK_MAX_CLIENTS) != 0) {
        r = -errno;
        close(fd);
        unlink(path);
        return r;
    }

    srv->listen_fd = fd;
    srv->listening = 1;
    return 0;
}

static void close_client(struct sock_client *c) {
    close(c->fd);
    memset(c, 0, sizeof(*c));
}

void sock_server_close(struct sock_server *srv) {
    size_t i;

    if (!srv)
        return;
    for (i = 0; i < SOCK_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use)
            close_client(&srv->clients[i]);
    }
    if (srv->listening)
        close(srv->listen_fd);
    memset(srv, 0, sizeof(*srv));
    srv->listen_fd = -1;
}

void sock_server_accept(struct sock_server *srv) {
    size_t i, slot;
    int fd;

    if (!srv || !srv->listening)
        return;
    for (;;) {
        fd = accept4(srv->listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR)
                continue;
            return; /* EAGAIN/EWOULDBLOCK (drained) or some other error: try next tick */
        }

        slot = SOCK_MAX_CLIENTS;
        for (i = 0; i < SOCK_MAX_CLIENTS; i++) {
            if (!srv->clients[i].in_use) {
                slot = i;
                break;
            }
        }
        if (slot == SOCK_MAX_CLIENTS) {
            close(fd); /* no room: refuse rather than jam the backlog */
            continue;
        }
        memset(&srv->clients[slot], 0, sizeof(srv->clients[slot]));
        srv->clients[slot].fd = fd;
        srv->clients[slot].in_use = 1;
    }
}

size_t sock_server_poll_fds(const struct sock_server *srv, struct pollfd *pfds) {
    size_t i;

    if (!srv) {
        for (i = 0; i < SOCK_POLL_FDS; i++) {
            pfds[i].fd = -1;
            pfds[i].events = 0;
        }
        return SOCK_POLL_FDS;
    }

    pfds[0].fd = srv->listening ? srv->listen_fd : -1;
    pfds[0].events = POLLIN;
    for (i = 0; i < SOCK_MAX_CLIENTS; i++) {
        const struct sock_client *c = &srv->clients[i];

        if (!c->in_use) {
            pfds[1 + i].fd = -1;
            pfds[1 + i].events = 0;
            continue;
        }
        pfds[1 + i].fd = c->fd;
        pfds[1 + i].events = (short)(POLLIN | (c->out_len > c->out_pos ? POLLOUT : 0));
    }
    return SOCK_POLL_FDS;
}

/* Returns 0 (fully flushed), 1 (still pending: EAGAIN), or -1 (fatal). Uses
 * send()+MSG_NOSIGNAL, not write(): a client that already closed its end
 * makes this EPIPE, and plain write() would also raise SIGPIPE, whose
 * default action kills the whole daemon over one disconnected ui -- sock.c
 * handles that error itself (the -1 below), so it doesn't need the signal. */
static int flush_out(struct sock_client *c) {
    ssize_t w;

    while (c->out_pos < c->out_len) {
        w = send(c->fd, c->out + c->out_pos, c->out_len - c->out_pos, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return 1;
            if (errno == EINTR)
                continue;
            return -1;
        }
        c->out_pos += (size_t)w;
    }
    c->out_len = 0;
    c->out_pos = 0;
    return 0;
}

int sock_server_service(struct sock_server *srv, size_t idx, char *line, size_t bufsz) {
    struct sock_client *c;
    char *nl;
    ssize_t r;
    size_t line_len, consumed;

    if (!srv || idx >= SOCK_MAX_CLIENTS || !line || bufsz == 0)
        return -1;
    c = &srv->clients[idx];
    if (!c->in_use)
        return -1;

    if (flush_out(c) < 0) {
        close_client(c);
        return -1;
    }

    nl = memchr(c->in, '\n', c->in_len);
    if (!nl) {
        r = read(c->fd, c->in + c->in_len, sizeof(c->in) - c->in_len);
        if (r == 0) {
            close_client(c);
            return -1;
        }
        if (r < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                return 0; /* try again next tick either way: simplest, no spin risk */
            close_client(c);
            return -1;
        }
        c->in_len += (size_t)r;
        nl = memchr(c->in, '\n', c->in_len);
        if (!nl) {
            if (c->in_len == sizeof(c->in)) {
                close_client(c); /* a line that never fit: protocol violation */
                return -1;
            }
            return 0; /* partial line: wait for more */
        }
    }

    line_len = (size_t)(nl - c->in);
    consumed = line_len + 1; /* + the \n itself */
    if (line_len > 0 && c->in[line_len - 1] == '\r')
        line_len--;
    if (line_len >= bufsz)
        line_len = bufsz - 1; /* defensive; callers pass >= SOCK_LINE_MAX */
    memcpy(line, c->in, line_len);
    line[line_len] = '\0';

    memmove(c->in, c->in + consumed, c->in_len - consumed);
    c->in_len -= consumed;
    return 1;
}

int sock_server_reply(struct sock_server *srv, size_t idx, const char *msg) {
    struct sock_client *c;
    size_t len;
    int r;

    if (!srv || idx >= SOCK_MAX_CLIENTS || !msg)
        return -EINVAL;
    c = &srv->clients[idx];
    if (!c->in_use)
        return -EINVAL;
    if (c->out_len > c->out_pos) /* a previous reply hasn't fully flushed */
        return -EINVAL;
    len = strlen(msg);
    if (len + 1 >= sizeof(c->out)) /* + the \n this appends */
        return -EINVAL;

    memcpy(c->out, msg, len);
    c->out[len] = '\n';
    c->out_len = len + 1;
    c->out_pos = 0;

    r = flush_out(c);
    if (r < 0) {
        close_client(c);
        return -1;
    }
    //if(r>0) return 0;
    return r;
}
