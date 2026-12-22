// SPDX-License-Identifier: GPL-2.0-only
// In-guest userspace checks for the real driver and the test DMA provider.
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "modes.h"
#include "tinymjpeg.h"

#define REQUIRE(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "FAIL line %d: %s (errno %d)\n", __LINE__, #expr, errno); \
		exit(1); \
	} \
} while (0)

enum { OUT, CAP, QUEUES, DEPTH = 3 };
static const enum v4l2_buf_type types[] = {
	V4L2_BUF_TYPE_VIDEO_OUTPUT, V4L2_BUF_TYPE_VIDEO_CAPTURE
};

struct mapping {
	unsigned char *ptr;
	unsigned int size;
};

struct session {
	int fd;
	unsigned int serial, seq;
	struct mapping maps[QUEUES][DEPTH];
};

static unsigned long now_ms(void)
{
	struct timespec t;

	REQUIRE(!clock_gettime(CLOCK_MONOTONIC, &t));
	return t.tv_sec * 1000UL + t.tv_nsec / 1000000UL;
}

static unsigned int parameter(const char *name, int value)
{
	char path[128], buf[32] = { 0 };
	int fd, n;

	snprintf(path, sizeof(path), "/sys/module/tmj_sim/parameters/%s", name);
	fd = open(path, value < 0 ? O_RDONLY : O_WRONLY);
	REQUIRE(fd >= 0);
	if (value < 0) {
		REQUIRE(read(fd, buf, sizeof(buf) - 1) > 0);
	} else {
		n = snprintf(buf, sizeof(buf), "%d\n", value);
		REQUIRE(write(fd, buf, n) == n);
	}
	REQUIRE(!close(fd));
	return strtoul(buf, NULL, 10);
}

#define get(key) parameter(key, -1)
#define set(key, value) ((void)parameter(key, value))

static void wait_for(const char *key, unsigned int value)
{
	unsigned long deadline = now_ms() + 3000;

	while (get(key) != value) {
		REQUIRE(now_ms() < deadline);
		usleep(1000);
	}
}

static size_t file_data(const char *path, void *data, size_t capacity)
{
	FILE *f = fopen(path, "rb");
	size_t n;

	REQUIRE(f);
	n = fread(data, 1, capacity, f);
	REQUIRE(n && fgetc(f) == EOF && !ferror(f));
	REQUIRE(!fclose(f));
	return n;
}

static void setup(struct session *s, unsigned int quality)
{
	struct v4l2_control ctrl = { .id = V4L2_CID_JPEG_COMPRESSION_QUALITY,
				    .value = quality };
	struct v4l2_capability caps = { 0 };
	struct v4l2_format f = { .type = types[OUT] };
	int fd, q, i;

	fd = open("/dev/video0", O_RDWR | O_NONBLOCK);
	REQUIRE(fd >= 0);
	s->fd = fd;
	s->seq = 0;
	REQUIRE(!ioctl(fd, VIDIOC_QUERYCAP, &caps));
	REQUIRE(!strcmp((char *)caps.driver, "tinymjpeg"));
	REQUIRE(caps.device_caps & V4L2_CAP_VIDEO_M2M);
	REQUIRE(caps.device_caps & V4L2_CAP_STREAMING);

	f.fmt.pix.width = 63;
	f.fmt.pix.height = 17;
	REQUIRE(!ioctl(fd, VIDIOC_TRY_FMT, &f));
	REQUIRE(f.fmt.pix.width == 48 && f.fmt.pix.height == 8);
	for (q = CAP; q >= OUT; q--) {
		struct v4l2_fmtdesc fmt = { .type = types[q] };
		unsigned int pixel = q == CAP ? V4L2_PIX_FMT_JPEG : V4L2_PIX_FMT_YUYV;

		REQUIRE(!ioctl(fd, VIDIOC_ENUM_FMT, &fmt));
		REQUIRE(fmt.pixelformat == pixel);
		f = (struct v4l2_format){ .type = types[q] };
		f.fmt.pix.width = 64;
		f.fmt.pix.height = 8;
		f.fmt.pix.pixelformat = pixel;
		REQUIRE(!ioctl(fd, VIDIOC_S_FMT, &f));
		REQUIRE(f.fmt.pix.width == 64 && f.fmt.pix.height == 8);
		REQUIRE(f.fmt.pix.sizeimage == (q == OUT ? 1024 : 5120));
		REQUIRE(f.fmt.pix.bytesperline == (q == OUT ? 128 : 0));
	}
	REQUIRE(!ioctl(fd, VIDIOC_S_CTRL, &ctrl));
	ctrl.value = 0;
	REQUIRE(!ioctl(fd, VIDIOC_G_CTRL, &ctrl) && (unsigned int)ctrl.value == quality);

	for (q = OUT; q < QUEUES; q++) {
		struct v4l2_requestbuffers req = {
			.type = types[q], .count = DEPTH - 1, .memory = V4L2_MEMORY_MMAP,
		};
		struct v4l2_create_buffers extra = {
			.format.type = types[q], .count = 1, .memory = V4L2_MEMORY_MMAP,
		};

		REQUIRE(!ioctl(fd, VIDIOC_REQBUFS, &req) && req.count == DEPTH - 1);
		REQUIRE(!ioctl(fd, VIDIOC_G_FMT, &extra.format));
		REQUIRE(!ioctl(fd, VIDIOC_CREATE_BUFS, &extra));
		REQUIRE(extra.index == DEPTH - 1 && extra.count == 1);
		for (i = 0; i < DEPTH; i++) {
			struct v4l2_buffer b = {
				.type = types[q], .memory = V4L2_MEMORY_MMAP, .index = i,
			};
			struct mapping *m = &s->maps[q][i];

			REQUIRE(!ioctl(fd, VIDIOC_QUERYBUF, &b));
			m->size = b.length;
			m->ptr = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED,
				      fd, b.m.offset);
			REQUIRE(m->ptr != MAP_FAILED);
		}
	}
	REQUIRE(ioctl(fd, VIDIOC_S_FMT, &f) < 0 && errno == EBUSY);
}

static void formats(void)
{
	int fd = open("/dev/video0", O_RDWR | O_NONBLOCK);
	struct v4l2_frmsizeenum size = { .pixel_format = V4L2_PIX_FMT_YUYV };
	struct v4l2_format f = { .type = types[OUT] };

	REQUIRE(fd >= 0);
	for (size.index = 0; size.index < 4; size.index++) {
		REQUIRE(!ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &size));
		REQUIRE(size.type == V4L2_FRMSIZE_TYPE_DISCRETE);
		REQUIRE(size.discrete.width == (size.index + 1) * 16 && size.discrete.height == 8);
	}
	REQUIRE(ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &size) < 0 && errno == EINVAL);
	REQUIRE(!ioctl(fd, VIDIOC_G_FMT, &f));
	REQUIRE(f.fmt.pix.colorspace == V4L2_COLORSPACE_JPEG);
	f.fmt.pix.colorspace = V4L2_COLORSPACE_REC709;
	f.fmt.pix.ycbcr_enc = V4L2_YCBCR_ENC_709;
	f.fmt.pix.quantization = V4L2_QUANTIZATION_LIM_RANGE;
	f.fmt.pix.xfer_func = V4L2_XFER_FUNC_709;
	f.fmt.pix.priv = V4L2_PIX_FMT_PRIV_MAGIC;
	REQUIRE(!ioctl(fd, VIDIOC_S_FMT, &f));
	f = (struct v4l2_format){ .type = types[CAP] };
	REQUIRE(!ioctl(fd, VIDIOC_G_FMT, &f));
	REQUIRE(f.fmt.pix.colorspace == V4L2_COLORSPACE_REC709);
	REQUIRE(f.fmt.pix.ycbcr_enc == V4L2_YCBCR_ENC_709);
	REQUIRE(f.fmt.pix.quantization == V4L2_QUANTIZATION_LIM_RANGE);
	REQUIRE(f.fmt.pix.xfer_func == V4L2_XFER_FUNC_709);
	REQUIRE(!close(fd));
	puts("PASS discrete frame sizes and color metadata propagation");
}

static void destroy(struct session *s)
{
	int q, i;

	for (q = OUT; q < QUEUES; q++)
		for (i = 0; i < DEPTH; i++)
			REQUIRE(!munmap(s->maps[q][i].ptr, s->maps[q][i].size));
	REQUIRE(!close(s->fd));
}

static void queue(struct session *s, unsigned int i, unsigned int stamp, bool other)
{
	struct v4l2_buffer src = {
		.type = types[OUT], .memory = V4L2_MEMORY_MMAP, .index = i,
		.timestamp.tv_sec = s->serial, .timestamp.tv_usec = stamp,
		.bytesused = 1024, .field = V4L2_FIELD_NONE,
	};
	struct v4l2_buffer dst = {
		.type = types[CAP], .memory = V4L2_MEMORY_MMAP, .index = DEPTH - 1 - i,
	};

	REQUIRE(file_data(other ? "/other.yuyv" : "/input.yuyv",
			  s->maps[OUT][i].ptr, 1024) == 1024);
	memset(s->maps[CAP][dst.index].ptr, 0x6a, s->maps[CAP][dst.index].size);
	REQUIRE(!ioctl(s->fd, VIDIOC_QBUF, &dst));
	REQUIRE(!ioctl(s->fd, VIDIOC_QBUF, &src));
}

static void start(struct session *s)
{
	REQUIRE(!ioctl(s->fd, VIDIOC_STREAMON, &types[CAP]));
	REQUIRE(!ioctl(s->fd, VIDIOC_STREAMON, &types[OUT]));
}

static void stop(struct session *s)
{
	REQUIRE(!ioctl(s->fd, VIDIOC_STREAMOFF, &types[OUT]));
	REQUIRE(!ioctl(s->fd, VIDIOC_STREAMOFF, &types[CAP]));
	s->seq = 0;
}

static void empty(struct session *s)
{
	int q;

	for (q = OUT; q < QUEUES; q++) {
		struct v4l2_buffer b = { .memory = V4L2_MEMORY_MMAP, .type = types[q] };

		REQUIRE(ioctl(s->fd, VIDIOC_DQBUF, &b) < 0 && errno == EAGAIN);
	}
}

static void receive(struct session *s, unsigned int i, unsigned int stamp, const char *jpeg)
{
	struct pollfd pollfd = { .fd = s->fd, .events = POLLIN };
	struct v4l2_buffer b[QUEUES] = { 0 };
	unsigned char expected[5120];
	struct mapping *m = &s->maps[CAP][DEPTH - 1 - i];
	size_t n;
	int q;

	REQUIRE(poll(&pollfd, 1, 4000) == 1 && (pollfd.revents & POLLIN));
	for (q = CAP; q >= OUT; q--) {
		b[q].type = types[q];
		b[q].memory = V4L2_MEMORY_MMAP;
		REQUIRE(!ioctl(s->fd, VIDIOC_DQBUF, &b[q]));
		REQUIRE(b[q].index == (q == OUT ? i : DEPTH - 1 - i));
		REQUIRE(b[q].sequence == s->seq);
		REQUIRE(b[q].timestamp.tv_sec == s->serial && b[q].timestamp.tv_usec == stamp);
		REQUIRE(!!(b[q].flags & V4L2_BUF_FLAG_ERROR) == !jpeg);
	}
	s->seq++;
	if (!jpeg) {
		REQUIRE(!b[CAP].bytesused);
		return;
	}
	n = file_data(jpeg, expected, sizeof(expected));
	REQUIRE(b[CAP].bytesused == n && (b[CAP].flags & V4L2_BUF_FLAG_KEYFRAME));
	REQUIRE(!memcmp(expected, m->ptr, n));
	REQUIRE(n < m->size && m->ptr[n] == 0x6a);
}

static void callback_order(struct session *s, int mode)
{
	unsigned int before = get("requests");

	set("mode", mode);
	set("hold", 1);
	queue(s, 0, 111, false);
	REQUIRE(!ioctl(s->fd, VIDIOC_STREAMON, &types[CAP]));
	usleep(15000);
	REQUIRE(get("requests") == before);
	REQUIRE(!ioctl(s->fd, VIDIOC_STREAMON, &types[OUT]));
	wait_for("requests", before + 1);
	wait_for("first", mode == TX_FIRST ? TMJ_TX_DONE : TMJ_RX_DONE);
	usleep(25000);
	empty(s);
	set("hold", 0);
	receive(s, 0, 111, "/reference.jpg");
	empty(s);
	stop(s);
	printf("PASS %s first, no early or duplicate dequeue\n", mode == TX_FIRST ? "TX" : "RX");
}

static void multiple(struct session *a)
{
	struct session b = { .serial = 200 };
	int i;

	setup(&b, 50);
	set("mode", TX_FIRST);
	set("hold", 1);
	for (i = 0; i < DEPTH; i++) {
		queue(a, i, i + 1, i == 1);
		queue(&b, i, i + 77, false);
	}
	start(a);
	start(&b);
	wait_for("first", TMJ_TX_DONE);
	empty(&b);
	set("hold", 0);
	for (i = 0; i < DEPTH; i++) {
		receive(a, i, i + 1, i == 1 ? "/other.jpg" : "/reference.jpg");
		receive(&b, i, i + 77, "/q50.jpg");
	}
	empty(a);
	empty(&b);
	stop(a);
	stop(&b);
	destroy(&b);
	puts("PASS two handles, six queued pairs, Q95/Q50 and timestamps");
}

static void inject(struct session *s, unsigned int mode, const char *name)
{
	unsigned int before = get("syncs");
	unsigned int n = mode == FAIL_PREP_TX ? 1 : mode == FAIL_PREP_RX ? 0 : 2;
	unsigned long begin;

	set("mode", mode);
	queue(s, 1, 441, false);
	begin = now_ms();
	start(s);
	receive(s, 1, 441, NULL);
	if (mode == TIMEOUT)
		REQUIRE(now_ms() - begin >= 1800);
	else
		REQUIRE(now_ms() - begin < 1800);
	REQUIRE(get("syncs") == before + n);
	empty(s);
	set("mode", RX_FIRST);
	queue(s, 2, 442, true);
	receive(s, 2, 442, "/other.jpg");
	empty(s);
	stop(s);
	printf("PASS %s, error pair and same-stream recovery\n", name);
}

static void cancel(struct session *s, bool close_fd)
{
	unsigned int before = get("requests"), late = get("late"), syncs = get("syncs");

	set("mode", LATE_RX);
	queue(s, 1, 111, false);
	queue(s, 2, 112, true);
	start(s);
	wait_for("requests", before + 1);
	wait_for("first", TMJ_TX_DONE);
	if (close_fd) {
		destroy(s);
		setup(s, 95);
	} else {
		stop(s);
	}
	REQUIRE(get("late") == late + 1 && get("syncs") == syncs + 2);
	REQUIRE(get("requests") == before + 1);
	set("mode", TX_FIRST);
	queue(s, 0, 113, false);
	start(s);
	receive(s, 0, 113, "/reference.jpg");
	empty(s);
	stop(s);
	printf("PASS %s during transfer, late RX callback drained and restart\n",
	       close_fd ? "close" : "STREAMOFF");
}

static void bind_driver(const char *op)
{
	char path[128];
	int fd;

	snprintf(path, sizeof(path), "/sys/bus/platform/drivers/tinymjpeg/%s", op);
	fd = open(path, O_WRONLY);
	REQUIRE(fd >= 0);
	REQUIRE(write(fd, "tinymjpeg", 9) == 9);
	REQUIRE(!close(fd));
}

static void unbind_active(struct session *a)
{
	struct session b = { .serial = 300 };
	struct v4l2_capability caps;
	unsigned int before = get("requests"), late = get("late");

	setup(&b, 50);
	set("mode", LATE_RX);
	queue(a, 0, 1, false);
	start(a);
	wait_for("requests", before + 1);
	wait_for("first", TMJ_TX_DONE);
	queue(&b, 1, 2, false);
	start(&b);
	bind_driver("unbind");
	REQUIRE(get("late") == late + 1 && get("requests") == before + 1);
	REQUIRE(ioctl(a->fd, VIDIOC_QUERYCAP, &caps) < 0 && errno == ENODEV);
	REQUIRE(ioctl(b.fd, VIDIOC_QUERYCAP, &caps) < 0 && errno == ENODEV);
	destroy(&b);
	destroy(a);
	bind_driver("bind");
	setup(a, 95);
	set("mode", TX_FIRST);
	queue(a, 2, 8, false);
	start(a);
	receive(a, 2, 8, "/reference.jpg");
	empty(a);
	stop(a);
	puts("PASS unbind with active and waiting handles, rebind and encode");
}

int main(void)
{
	struct session a = { .serial = 100 };
	struct v4l2_buffer short_buf = {
		.type = types[OUT], .memory = V4L2_MEMORY_MMAP, .bytesused = 256,
	};

	setvbuf(stdout, NULL, _IONBF, 0);
	REQUIRE(!access("/sys/module/tmj_sim/parameters/mode", W_OK));
	formats();
	setup(&a, 95);
	REQUIRE(ioctl(a.fd, VIDIOC_QBUF, &short_buf) < 0 && errno == EINVAL);
	puts("PASS format negotiation, quality, busy queues and short input");
	callback_order(&a, TX_FIRST);
	callback_order(&a, RX_FIRST);
	multiple(&a);
	inject(&a, FAIL_PREP_RX, "RX prepare failed");
	inject(&a, FAIL_PREP_TX, "TX prepare failed");
	inject(&a, FAIL_TX, "TX DMA error");
	inject(&a, FAIL_RX, "RX DMA error");
	inject(&a, BAD_PACKET, "bad TLAST");
	inject(&a, BAD_KEEP, "bad TKEEP");
	inject(&a, OVERFLOW, "overflow before DMA completion");
	inject(&a, ZERO_BYTES, "zero length");
	inject(&a, BAD_LENGTH, "mismatched counters");
	inject(&a, BAD_RESIDUE, "RX residue mismatch");
	inject(&a, TIMEOUT, "missing RX timeout");
	cancel(&a, false);
	cancel(&a, true);
	unbind_active(&a);
	destroy(&a);
	REQUIRE(get("faults") == 0 && get("stops") == get("syncs"));
	printf("PASS DMA checks, %u starts, %u synchronized stops, %u late callbacks\n",
	       get("requests"), get("syncs"), get("late"));
	return 0;
}
