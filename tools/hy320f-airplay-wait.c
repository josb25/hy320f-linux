/*
 * hy320f-airplay-wait: wait for the first byte on a systemd-accepted TCP socket
 * (fd 0) via MSG_PEEK, then exec the given command (unmodified mpv) with fd 0
 * intact. Avoids keeping an idle ~25 MB mpv process around while UxPlay holds
 * a pre-opened tcpclientsink connection between AirPlay sessions.
 */
#include <errno.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	unsigned char b;
	ssize_t n;

	if (argc < 2) {
		fprintf(stderr, "usage: %s <cmd> [args...]\n", argv[0]);
		return 2;
	}

	do {
		n = recv(STDIN_FILENO, &b, 1, MSG_PEEK);
	} while (n < 0 && errno == EINTR);

	if (n <= 0)
		return 0;

	execv(argv[1], &argv[1]);
	perror("execv");
	return 127;
}
