#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define DEV0 "/dev/sbpipe0"
#define DEV1 "/dev/sbpipel"

static int passed = 0;
static int failed = 0;

static void check(int cond, const char *id, const char *desc)
{
	if (cond) {
		printf("[PASS] %s: %s\n", id, desc);
		fflush(stdout);
		passed++;
	} else {
		printf("[FAIL] %s: %s (errno=%d: %s)\n", id, desc, errno, strerror(errno));
		failed++;
	}
}

static void test_lseek_espipe(void)
{
	int fd = open(DEV0, O_RDWR);
	if (fd < 0) {
		check(0, "TC01", "open DEV0 failed");
		return;
	}
	errno = 0;
	off_t off = lseek(fd, 0, SEEK_SET);
	check(off == -1 && errno == ESPIPE, "TC01", "lseek returns -1 with ESPIPE");
	close(fd);
}

static void test_basic_fifo(void)
{
	int fd = open(DEV0, O_RDWR);
	char wbuf[] = "sbpipe-fifo-test-1234";
	char rbuf[64] = {0};

	ssize_t nw = write(fd, wbuf, strlen(wbuf));
	ssize_t nr = read(fd, rbuf, sizeof(rbuf));
	check(nw == (ssize_t)strlen(wbuf) && nr == nw && memcmp(wbuf, rbuf, nw) == 0,
	      "TC02", "basic FIFO write/read matches");
	close(fd);
}

static void test_device_isolation(void)
{
	int fd0 = open(DEV0, O_RDWR | O_NONBLOCK);
	int fd1 = open(DEV1, O_RDWR | O_NONBLOCK);
	char msg[] = "only-dev0";
	char rbuf[32] = {0};

	if (write(fd0, msg, strlen(msg)) < 0) {}
	errno = 0;
	ssize_t r1 = read(fd1, rbuf, sizeof(rbuf));
	check(r1 == -1 && errno == EAGAIN, "TC03", "DEV1 does not see data written to DEV0");

	ssize_t r0 = read(fd0, rbuf, sizeof(rbuf));
	check(r0 == (ssize_t)strlen(msg) && memcmp(rbuf, msg, r0) == 0,
	      "TC03b", "DEV0 still holds its own data");
	close(fd0);
	close(fd1);
}

static void test_eof_no_writer(void)
{
	int fd = open(DEV0, O_RDONLY);
	char buf[16];
	ssize_t n = read(fd, buf, sizeof(buf));
	check(n == 0, "TC04", "read on empty buffer with no writers returns 0 (EOF)");
	close(fd);
}

static void test_nonblock(void)
{
	int wfd = open(DEV0, O_WRONLY | O_NONBLOCK);
	int rfd = open(DEV0, O_RDONLY | O_NONBLOCK);
	char buf[256];
	memset(buf, 'A', sizeof(buf));

	errno = 0;
	ssize_t nr = read(rfd, buf, 16);
	check(nr == -1 && errno == EAGAIN, "TC05a", "O_NONBLOCK read on empty returns EAGAIN");

	while (write(wfd, buf, sizeof(buf)) > 0) {}
	check(errno == EAGAIN, "TC05b", "O_NONBLOCK write on full returns EAGAIN");

	while (read(rfd, buf, sizeof(buf)) > 0) {}
	close(rfd);
	close(wfd);
}

static void test_efault(void)
{
	int fd = open(DEV0, O_RDWR | O_NONBLOCK);
	char buf[16];

	errno = 0;
	volatile uintptr_t addr_w = 0x1;
	ssize_t nw = write(fd, (const void *)addr_w, 16);
	check(nw == -1 && errno == EFAULT, "TC06a", "invalid user ptr on write returns EFAULT");

	errno = 0;
	ssize_t nr = read(fd, buf, 16);
	check(nr == -1 && errno == EAGAIN, "TC06b", "buffer unchanged after write EFAULT");

	if (write(fd, "ok", 2) < 0) {}
	errno = 0;
	volatile uintptr_t addr_r = 0x1;
	nr = read(fd, (void *)addr_r, 2);
	check(nr == -1 && errno == EFAULT, "TC06c", "invalid user ptr on read returns EFAULT");
	close(fd);
}

static void test_poll(void)
{
	int fd = open(DEV0, O_RDWR | O_NONBLOCK);
	struct pollfd pfd = { .fd = fd, .events = POLLIN | POLLOUT };
	char buf[16] = "poll";

	int ret = poll(&pfd, 1, 100);
	check(ret > 0 && (pfd.revents & POLLOUT) && !(pfd.revents & POLLIN),
	      "TC07a", "poll empty with writer: POLLOUT only");

	if (write(fd, buf, 4) < 0) {}
	pfd.revents = 0;
	ret = poll(&pfd, 1, 100);
	check(ret > 0 && (pfd.revents & POLLIN) && (pfd.revents & POLLOUT),
	      "TC07b", "poll non-empty non-full: POLLIN | POLLOUT");

	if (read(fd, buf, 4) < 0) {}
	close(fd);
}

static void sig_handler(int sig) { (void)sig; }

static void *signal_sender(void *arg)
{
	pthread_t target = *(pthread_t *)arg;
	usleep(100000);
	pthread_kill(target, SIGUSR1);
	return NULL;
}

static void test_signal_interrupt(void)
{
	struct sigaction sa = {0};
	sa.sa_handler = sig_handler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;
	sigaction(SIGUSR1, &sa, NULL);

	int wfd = open(DEV0, O_WRONLY);
	int rfd = open(DEV0, O_RDONLY);
	pthread_t self = pthread_self(), tid;
	pthread_create(&tid, NULL, signal_sender, &self);

	char buf[16];
	errno = 0;
	ssize_t n = read(rfd, buf, sizeof(buf));
	pthread_join(tid, NULL);

	check(n == -1 && errno == EINTR, "TC08", "blocking read interrupted by signal (ERESTARTSYS->EINTR)");
	close(rfd);
	close(wfd);
}

#define NUM_WRITERS 4
#define NUM_READERS 4
#define STRESS_SECS 60

struct pkt {
	uint32_t writer_id;
	uint32_t seq;
	uint32_t csum;
	uint8_t  pad[20];
};

static volatile int stop_writers = 0;
static uint32_t expected_total[NUM_WRITERS];
static pthread_mutex_t stat_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t seen_count[NUM_WRITERS];
static uint32_t bad_pkt = 0;

static uint32_t calc_csum(uint32_t wid, uint32_t seq)
{
	return (wid * 2654435761u) ^ (seq * 40503u) ^ 0xA5A55A5Au;
}

static void *writer_thread(void *arg)
{
	uint32_t wid = (uint32_t)(uintptr_t)arg;
	int fd = open(DEV0, O_WRONLY);
	uint32_t seq = 0;
	struct pkt p;

	memset(p.pad, (int)('A' + wid), sizeof(p.pad));
	while (!stop_writers) {
		p.writer_id = wid;
		p.seq = seq;
		p.csum = calc_csum(wid, seq);
		ssize_t nw = write(fd, &p, sizeof(p));
		if (nw == (ssize_t)sizeof(p)) {
			seq++;
		} else if (nw < 0 && errno == EINTR) {
			continue;
		} else {
			pthread_mutex_lock(&stat_lock);
			bad_pkt++;
			pthread_mutex_unlock(&stat_lock);
			break;
		}
	}
	expected_total[wid] = seq;
	close(fd);
	return NULL;
}

static void *reader_thread(void *arg)
{
	(void)arg;
	int fd = open(DEV0, O_RDONLY);
	struct pkt p;

	for (;;) {
		ssize_t nr = read(fd, &p, sizeof(p));
		if (nr == 0)
			break;
		if (nr < 0) {
			if (errno == EINTR)
				continue;
			pthread_mutex_lock(&stat_lock);
			bad_pkt++;
			pthread_mutex_unlock(&stat_lock);
			break;
		}
		if (nr != (ssize_t)sizeof(p) ||
		    p.writer_id >= NUM_WRITERS ||
		    p.csum != calc_csum(p.writer_id, p.seq)) {
			pthread_mutex_lock(&stat_lock);
			bad_pkt++;
			pthread_mutex_unlock(&stat_lock);
			continue;
		}
		pthread_mutex_lock(&stat_lock);
		seen_count[p.writer_id]++;
		pthread_mutex_unlock(&stat_lock);
	}
	close(fd);
	return NULL;
}

static void test_stress_60s(int secs)
{
	pthread_t wt[NUM_WRITERS], rt[NUM_READERS];
	memset(expected_total, 0, sizeof(expected_total));
	memset(seen_count, 0, sizeof(seen_count));
	bad_pkt = 0;
	stop_writers = 0;

	for (int i = 0; i < NUM_READERS; i++)
		pthread_create(&rt[i], NULL, reader_thread, NULL);
	for (int i = 0; i < NUM_WRITERS; i++)
		pthread_create(&wt[i], NULL, writer_thread, (void *)(uintptr_t)i);

	printf("   stress running (%dW+%dR for %ds)...\n", NUM_WRITERS, NUM_READERS, secs);
	fflush(stdout);
	sleep(secs);
	stop_writers = 1;

	struct timespec ts;
	for (int i = 0; i < NUM_WRITERS; i++) {
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec += 10;
		if (pthread_timedjoin_np(wt[i], NULL, &ts) != 0) {
			printf("   WARN: writer %d timed out, cancelling\n", i);
			pthread_cancel(wt[i]);
			pthread_join(wt[i], NULL);
			bad_pkt++;
		}
	}
	for (int i = 0; i < NUM_READERS; i++) {
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec += 10;
		if (pthread_timedjoin_np(rt[i], NULL, &ts) != 0) {
			printf("   WARN: reader %d timed out, cancelling\n", i);
			pthread_cancel(rt[i]);
			pthread_join(rt[i], NULL);
			bad_pkt++;
		}
	}

	int ok = (bad_pkt == 0);
	uint64_t tot_w = 0, tot_r = 0;
	for (int i = 0; i < NUM_WRITERS; i++) {
		tot_w += expected_total[i];
		tot_r += seen_count[i];
		if (expected_total[i] != seen_count[i])
			ok = 0;
	}
	printf("   stress stats: written=%llu packets, read=%llu packets, bad=%u\n",
	       (unsigned long long)tot_w, (unsigned long long)tot_r, bad_pkt);
	check(ok, "TC09", "4W+4R stress test: no loss, no duplication, no interleaving");
}

int main(int argc, char **argv)
{
	int stress_secs = (argc > 1) ? atoi(argv[1]) : STRESS_SECS;

	test_lseek_espipe();
	test_basic_fifo();
	test_device_isolation();
	test_eof_no_writer();
	test_nonblock();
	test_efault();
	test_poll();
	test_signal_interrupt();
	test_stress_60s(stress_secs);

	printf("\nSUMMARY: %d passed, %d failed\n", passed, failed);
	return failed == 0 ? 0 : 1;
}
