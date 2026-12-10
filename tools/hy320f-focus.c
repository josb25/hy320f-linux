// hy320f-focus: the HY320F's motorized lens focus.
//
// The lens is moved by a 4-phase stepper (vendor DT `motor_ctr`,
// "motor-control"): phases on PH13, PH18, PH6, PH7 (active high), the
// vendor half-step table 01 09 08 0a 02 06 04 05 (the reverse for the other
// way), and an end stop (`limiter-up`, PH14). Measured 2026-11-18: 400
// half-steps visibly change the focus; the end stop reads 0 near **both**
// ends of the travel (from ~2100 half-steps up of the user's focus, and in
// the last ~700 at the bottom) and 1 in between. So a move stops where it
// turns 0, and at an end (known by the direction that reached it) only
// moves back away from it run.
//
// Uses the mainline H726 pinctrl driver (`2000000.pinctrl`) via Linux GPIO
// chardev v2 (/dev/gpiochip*, <linux/gpio.h>) — no /dev/mem access.
// Bank PH = bank 7 * 32 = 224.
//
// Usage:
//   hy320f-focus daemon     owns the motor; takes commands on SOCKET
//   hy320f-focus up|down    one press: STEP half-steps (as a client)
//   hy320f-focus move N     N half-steps, N > 0 up (as a client)
//   hy320f-focus limit      end stop level, 0 = reached (needs root)
// The phase lines are released between moves (no holding current).
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/gpio.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define SOCKET "/run/hy320f-focus.sock"
#define PH_BASE (7 * 32)
#define LIMIT_LINE (PH_BASE + 14)
#define STEP 40          // half-steps per key press
#define STEP_MS 2        // per half-step
#define MAX_MOVE 4000    // half-steps in one command

static const uint32_t phase_line[4] = {
	PH_BASE + 13, PH_BASE + 18, PH_BASE + 6, PH_BASE + 7
};
static const uint8_t table[8] = {0x01, 0x09, 0x08, 0x0a, 0x02, 0x06, 0x04, 0x05};

static int chip_fd = -1;
static int phase;  // index into `table`, kept across moves

static int open_pinctrl_chip(void)
{
	char path[32];
	for (int i = 0; i < 8; i++) {
		snprintf(path, sizeof(path), "/dev/gpiochip%d", i);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			continue;
		struct gpiochip_info info = {0};
		if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 &&
		    strstr(info.label, "2000000.pinctrl")) {
			chip_fd = fd;
			return 0;
		}
		close(fd);
	}
	chip_fd = open("/dev/gpiochip0", O_RDONLY | O_CLOEXEC);
	if (chip_fd < 0) {
		perror("/dev/gpiochip0");
		return -1;
	}
	return 0;
}

static int request_limit(void)
{
	struct gpio_v2_line_request req = {0};
	req.offsets[0] = LIMIT_LINE;
	req.num_lines = 1;
	req.config.flags = GPIO_V2_LINE_FLAG_INPUT;
	strncpy(req.consumer, "hy320f-focus", sizeof(req.consumer) - 1);
	if (ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, &req) < 0) {
		perror("GPIO_V2_GET_LINE_IOCTL(limit)");
		return -1;
	}
	return req.fd;
}

static int request_phases(void)
{
	struct gpio_v2_line_request req = {0};
	for (int i = 0; i < 4; i++)
		req.offsets[i] = phase_line[i];
	req.num_lines = 4;
	req.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
	req.config.num_attrs = 1;
	req.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
	req.config.attrs[0].attr.values = 0;
	req.config.attrs[0].mask = 0x0f;
	strncpy(req.consumer, "hy320f-focus", sizeof(req.consumer) - 1);
	if (ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, &req) < 0) {
		perror("GPIO_V2_GET_LINE_IOCTL(phases)");
		return -1;
	}
	return req.fd;
}

static int read_limit_raw(int limit_fd)
{
	struct gpio_v2_line_values vals = {.mask = 1};
	if (ioctl(limit_fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &vals) < 0) {
		perror("GPIO_V2_LINE_GET_VALUES_IOCTL");
		return 1;
	}
	return (int)(vals.bits & 1);
}

static void set_phases(int phase_fd, uint8_t mask)
{
	struct gpio_v2_line_values vals = {.bits = mask & 0x0f, .mask = 0x0f};
	if (ioctl(phase_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &vals) < 0)
		perror("GPIO_V2_LINE_SET_VALUES_IOCTL");
}

// The end the lens is at: 1 up, -1 down, 0 none (or not known: at start
// inside an end zone, either way may run; the next edge tells).
static int end;

// Moves `n` half-steps (up if > 0); stops on entering an end zone.
static void move(long n)
{
	int dir = n < 0 ? -1 : 1;
	long count = n < 0 ? -n : n, done = 0;
	if (count > MAX_MOVE)
		count = MAX_MOVE;

	int limit_fd = request_limit();
	if (limit_fd < 0)
		return;
	int at_end = !read_limit_raw(limit_fd);
	if (at_end && end == dir) {
		fprintf(stderr, "at the %s end\n", dir > 0 ? "up" : "down");
		close(limit_fd);
		return;
	}
	if (!at_end)
		end = 0;
	int was_free = !at_end;

	int phase_fd = request_phases();
	if (phase_fd < 0) {
		close(limit_fd);
		return;
	}
	struct timespec delay = {0, STEP_MS * 1000000L};
	for (; done < count; done++) {
		int free = read_limit_raw(limit_fd);
		if (was_free && !free) {
			end = dir;
			break;
		}
		was_free = free;
		phase = (phase + dir + 8) % 8;
		set_phases(phase_fd, table[phase]);
		nanosleep(&delay, 0);
	}
	set_phases(phase_fd, 0);
	close(phase_fd);
	close(limit_fd);
	if (done < count)
		fprintf(stderr, "%s end after %ld half-steps\n", dir > 0 ? "up" : "down", done);
}

static int daemon_main(void)
{
	if (open_pinctrl_chip())
		return 1;
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	strncpy(addr.sun_path, SOCKET, sizeof(addr.sun_path) - 1);
	unlink(SOCKET);
	if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr))) {
		perror(SOCKET);
		return 1;
	}
	// The TV session (user tv, group tv) may send commands.
	struct group *tv = getgrnam("tv");
	if (tv && chown(SOCKET, 0, tv->gr_gid))
		perror("chown");
	chmod(SOCKET, 0660);
	fprintf(stderr, "listening on %s\n", SOCKET);
	char buf[64];
	for (;;) {
		ssize_t len = recv(fd, buf, sizeof(buf) - 1, 0);
		if (len < 0) {
			if (errno == EINTR)
				continue;
			perror("recv");
			return 1;
		}
		// A held key repeats faster than the motor steps: of what queued
		// up meanwhile only the newest counts, so the lens stops at most
		// one step after the key is let go.
		for (;;) {
			char newer[sizeof(buf)];
			ssize_t more = recv(fd, newer, sizeof(newer) - 1, MSG_DONTWAIT);
			if (more < 0)
				break;
			memcpy(buf, newer, more);
			len = more;
		}
		buf[len] = 0;
		long n;
		if (!strncmp(buf, "up", 2))
			n = STEP;
		else if (!strncmp(buf, "down", 4))
			n = -STEP;
		else if (sscanf(buf, "move %ld", &n) != 1)
			continue;
		move(n);
	}
}

static int send_command(const char *command)
{
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	strncpy(addr.sun_path, SOCKET, sizeof(addr.sun_path) - 1);
	if (fd < 0 || sendto(fd, command, strlen(command), 0, (struct sockaddr *)&addr,
			     sizeof(addr)) < 0) {
		perror(SOCKET);
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "daemon"))
		return daemon_main();
	if (argc >= 2 && (!strcmp(argv[1], "up") || !strcmp(argv[1], "down")))
		return send_command(argv[1]);
	if (argc >= 3 && !strcmp(argv[1], "move")) {
		char command[32];
		snprintf(command, sizeof(command), "move %ld", strtol(argv[2], 0, 0));
		return send_command(command);
	}
	if (argc >= 2 && !strcmp(argv[1], "limit")) {
		if (open_pinctrl_chip())
			return 1;
		int limit_fd = request_limit();
		if (limit_fd < 0)
			return 1;
		usleep(1000);
		printf("%d\n", read_limit_raw(limit_fd));
		close(limit_fd);
		return 0;
	}
	fprintf(stderr, "usage: hy320f-focus daemon | up | down | move N | limit\n");
	return 2;
}
