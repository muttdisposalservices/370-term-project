/* ctld's Unix domain socket server (CtldOutline.md §4): accept/read/write
 * framing for ui connections only -- no request parsing (ctldproto.h) or
 * state (ctldstate.h) lives here.
 *
 * Non-blocking throughout, multiplexed by the caller's poll() over
 * sock_server_poll_fds()'s array: slot 0 is the listening fd, slots
 * 1..SOCK_MAX_CLIENTS mirror g.clients[0..SOCK_MAX_CLIENTS-1] one-to-one
 * (inactive clients get an inert fd -1 entry), so the caller can always
 * index pfds[1 + i] for client i without hunting for it.
 *
 * Protocol framing: one request/response per line (CtldOutline.md §7).
 * sock_server_service() hands the caller one complete, NUL-terminated line
 * at a time (CR stripped, LF consumed) and must be called again on the same
 * client while it keeps returning 1, since more than one line can arrive in
 * a single read(). sock_server_reply() queues and opportunistically flushes
 * one reply line; the caller stops feeding that client more requests until
 * it stops returning 1 (poll() will report POLLOUT again once there's room,
 * which is this module's cue to keep draining a write that didn't fit in
 * one go -- no unbounded buffering, no business logic, just framing). */
#ifndef SOCK_H
#define SOCK_H

#include <poll.h>
#include <stddef.h>

#define SOCK_MAX_CLIENTS 8

/* Longest line either direction, NUL included. The binding case is a
 * LIST_PRESETS reply: "PRESETS" (7) plus up to CTLD_PRESET_MAX (16) names
 * of up to CTLD_NAME_MAX (31) chars each, " "-separated -- 7 + 16*32 = 519.
 * Revisit this if either of those grows. */
#define SOCK_LINE_MAX 640

/* Entries sock_server_poll_fds() writes: the listening fd plus one per
 * client slot. Size the caller's struct pollfd array to this. */
#define SOCK_POLL_FDS (1 + SOCK_MAX_CLIENTS)

struct sock_client {
    int fd;
    int in_use;
    char in[SOCK_LINE_MAX];
    size_t in_len;
    char out[SOCK_LINE_MAX];
    size_t out_len, out_pos;
};

struct sock_server {
    int listen_fd;
    int listening;
    struct sock_client clients[SOCK_MAX_CLIENTS];
};

/* Creates, binds (mode 0600) and listens on an AF_UNIX/SOCK_STREAM socket
 * at path, non-blocking, close-on-exec. Unlinks a stale path first (a
 * socket file left by a killed ctld; a live one simply fails to connect,
 * which is on the caller to notice). srv is zeroed first, so a failed open
 * leaves it safe to pass to sock_server_close(). Returns 0 or -errno
 * (-EINVAL if path doesn't fit in a struct sockaddr_un). */
int sock_server_open(struct sock_server *srv, const char *path);

/* Closes every client and the listening socket. Safe on a zeroed or
 * already-closed server. Does not unlink the socket path -- the next
 * sock_server_open() does that, same as this project's shm segments
 * outliving any one process. */
void sock_server_close(struct sock_server *srv);

/* Accepts as many pending connections as fit into free client slots. A
 * connection arriving with no free slot is accepted and immediately
 * closed, so it doesn't jam the listen backlog for everyone else. */
void sock_server_accept(struct sock_server *srv);

/* Writes exactly SOCK_POLL_FDS entries into pfds: the listening fd
 * (POLLIN), then one entry per client slot in order (POLLIN, plus POLLOUT
 * while a reply is still queued; fd -1, events 0 for an inactive slot, so
 * poll() ignores it but the indexing stays fixed). Always returns
 * SOCK_POLL_FDS. */
size_t sock_server_poll_fds(const struct sock_server *srv, struct pollfd *pfds);

/* Services client slot idx (0..SOCK_MAX_CLIENTS-1) once: opportunistically
 * flushes any queued reply, then either hands back an already-buffered line
 * or makes one non-blocking read() attempt. On a complete line, copies it
 * (NUL-terminated, LF and any preceding CR stripped) into line (bufsz
 * bytes; SOCK_LINE_MAX or more expected) and returns 1 -- call again for
 * this idx in case another full line is already buffered. Returns 0 if
 * nothing is complete yet, or -1 if the client was closed (EOF, a read/
 * write error, or a line that never fit before filling the buffer) and its
 * slot freed. */
int sock_server_service(struct sock_server *srv, size_t idx, char *line, size_t bufsz);

/* Queues msg (no trailing \n; one is appended) as client idx's reply and
 * makes one non-blocking write() attempt. Refuses (-EINVAL) if idx's queue
 * isn't already empty -- ctld's protocol is one reply per request, never
 * pipelined on the reply side, so the caller must wait for a prior 0/1
 * reply to finish draining (watch for POLLOUT) before sending the next.
 * Returns 0 if it was written out in full, 1 if some or all of it is still
 * queued (stop giving this client more work until POLLOUT fires again), -1
 * if the client died while flushing (its slot is already freed, same as
 * sock_server_service's -1), or -EINVAL (bad idx, idx not live, a queue
 * that wasn't empty, or msg too long to queue at all). */
int sock_server_reply(struct sock_server *srv, size_t idx, const char *msg);

#endif
