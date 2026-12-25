// How the GPU command stream's memory (NabGpuStream.h) goes from the executor to the engine. The stream lives in memory only, never in a
// file on storage: the engine rewrites its 96 MB ring all the time, and as a mapped file the kernel kept writing it back to the device's
// flash (wear; on the SHIELD TV's slow, nearly full eMMC every other write on /data waited behind it, the app's input among them).
//
// The executor creates the memory (Android: ASharedMemory, elsewhere memfd) and serves it on a Unix stream socket named after the stream
// path: "<NAB_GPU_SHM>.sock", or, when that does not fit in sun_path, a name in Linux's abstract namespace made from the path. Each
// connection gets one message: the region's size in bytes (uint64) with the descriptor attached (SCM_RIGHTS). The engine connects until
// an executor answers, maps the descriptor and closes it. Plain C, no engine headers: shared by both sides.
#ifndef NAB_GPU_SHARE_H
#define NAB_GPU_SHARE_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

// The socket's address for a stream path; returns the length to pass to bind / connect.
static inline socklen_t nabgpu_share_addr(const char* stream_path, struct sockaddr_un* a)
{
	memset(a, 0, sizeof *a); a->sun_family = AF_UNIX;
	const size_t n = strlen(stream_path);
	if (n + sizeof ".sock" <= sizeof a->sun_path)
	{
		memcpy(a->sun_path, stream_path, n); memcpy(a->sun_path + n, ".sock", sizeof ".sock");
		return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n + sizeof ".sock");
	}
	uint64_t h = 1469598103934665603ull;                                    // FNV-1a of the path
	for (size_t i = 0; i < n; i++) { h ^= (unsigned char)stream_path[i]; h *= 1099511628211ull; }
	const int k = snprintf(a->sun_path + 1, sizeof a->sun_path - 1, "nabgpu-%016llx", (unsigned long long)h);
	return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + k);
}

// Executor: hand the region (descriptor fd, bytes long) to the engine on an accepted connection. Returns 1 when sent.
static inline int nabgpu_share_send(int conn, int fd, uint64_t bytes)
{
	struct iovec io; io.iov_base = &bytes; io.iov_len = sizeof bytes;
	union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int))]; } c; memset(&c, 0, sizeof c);
	struct msghdr m; memset(&m, 0, sizeof m); m.msg_iov = &io; m.msg_iovlen = 1; m.msg_control = c.b; m.msg_controllen = sizeof c.b;
	struct cmsghdr* h = CMSG_FIRSTHDR(&m); h->cmsg_level = SOL_SOCKET; h->cmsg_type = SCM_RIGHTS; h->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(h), &fd, sizeof fd);
	return sendmsg(conn, &m, MSG_NOSIGNAL) == (ssize_t)sizeof bytes;
}

// Engine: ask the executor for the region. Returns its descriptor (map it, then close it) and its size in *bytes; -1 while no executor
// serves (no socket yet, or a stale one: ECONNREFUSED) or none answered within timeout_ms.
static inline int nabgpu_share_receive(const char* stream_path, uint64_t* bytes, int timeout_ms)
{
	struct sockaddr_un a; const socklen_t len = nabgpu_share_addr(stream_path, &a);
	const int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); if (s < 0) return -1;
	if (connect(s, (struct sockaddr*)&a, len) != 0) { close(s); return -1; }
	struct pollfd p; p.fd = s; p.events = POLLIN; p.revents = 0;
	if (poll(&p, 1, timeout_ms) != 1) { close(s); return -1; }
	uint64_t size = 0; struct iovec io; io.iov_base = &size; io.iov_len = sizeof size;
	union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int))]; } c; memset(&c, 0, sizeof c);
	struct msghdr m; memset(&m, 0, sizeof m); m.msg_iov = &io; m.msg_iovlen = 1; m.msg_control = c.b; m.msg_controllen = sizeof c.b;
	const ssize_t got = recvmsg(s, &m, MSG_CMSG_CLOEXEC); close(s);
	struct cmsghdr* h = got >= 0 ? CMSG_FIRSTHDR(&m) : NULL;
	if (!h || h->cmsg_level != SOL_SOCKET || h->cmsg_type != SCM_RIGHTS || h->cmsg_len < CMSG_LEN(sizeof(int))) return -1;
	int fd; memcpy(&fd, CMSG_DATA(h), sizeof fd);
	if (got != (ssize_t)sizeof size) { close(fd); return -1; }
	*bytes = size; return fd;
}
#endif
