#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void pump(int a, int b)
{
	int fd[2] = { a, b };
	struct pollfd p[2] = { { a, POLLIN, 0 }, { b, POLLIN, 0 } };
	char buf[65536];
	int open = 2;
	while (open > 0 && poll(p, 2, -1) > 0) {
		for (int i = 0; i < 2; i++) {
			if (!(p[i].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			ssize_t n = read(fd[i], buf, sizeof(buf));
			if (n <= 0) {
				shutdown(fd[!i], SHUT_WR);
				p[i].fd = -1;
				open--;
				continue;
			}
			for (ssize_t off = 0; off < n;) {
				ssize_t w = write(fd[!i], buf + off, (size_t)(n - off));
				if (w <= 0)
					return;
				off += w;
			}
		}
	}
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: %s PORT SOCKET\n", argv[0]);
		return 2;
	}
	pid_t parent = getppid();
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != parent)
		return 0;
	signal(SIGCHLD, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	int l = socket(AF_INET, SOCK_STREAM, 0), one = 1;
	struct sockaddr_in in = { .sin_family = AF_INET, .sin_port = htons((unsigned short)atoi(argv[1])) };
	in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (l < 0 || bind(l, (struct sockaddr *)&in, sizeof(in)) || listen(l, 128)) {
		perror("distcc-relay");
		return 1;
	}
	struct sockaddr_un un = { .sun_family = AF_UNIX };
	strncpy(un.sun_path, argv[2], sizeof(un.sun_path) - 1);
	for (;;) {
		int c = accept(l, NULL, NULL);
		if (c < 0)
			continue;
		if (fork() == 0) {
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			close(l);
			for (int try = 0; try < 50; try++) {
				int u = socket(AF_UNIX, SOCK_STREAM, 0);
				if (u >= 0 && connect(u, (struct sockaddr *)&un, sizeof(un)) == 0) {
					pump(c, u);
					_exit(0);
				}
				if (u >= 0)
					close(u);
				usleep(100000);
			}
			fprintf(stderr, "distcc-relay: %s: %m\n", un.sun_path);
			_exit(1);
		}
		close(c);
	}
}
