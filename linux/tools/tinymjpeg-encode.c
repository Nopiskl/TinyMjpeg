// SPDX-License-Identifier: GPL-2.0-only
// Encode one or more YUYV files on a single streaming V4L2 file handle.
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

struct queue {
	enum v4l2_buf_type type;
	unsigned int capacity;
	unsigned int length;
	unsigned char *data;
};

static void fail(const char *msg)
{
	fprintf(stderr, "%s\n", msg);
	exit(EXIT_FAILURE);
}

static void check(int rc, const char *what)
{
	if (rc < 0) {
		perror(what);
		exit(EXIT_FAILURE);
	}
}

static void xioctl(int fd, unsigned long request, void *arg, const char *what)
{
	int rc;

	do {
		rc = ioctl(fd, request, arg);
	} while (rc < 0 && errno == EINTR);
	check(rc, what);
}

#define call(fd, request, arg) xioctl(fd, request, arg, #request)

static unsigned int number(const char *s, unsigned int max)
{
	char *end;
	unsigned long v = strtoul(s, &end, 10);

	if (!v || v > max || *end)
		fail("Invalid size or quality");
	return v;
}

static void set_format(int fd, struct queue *q, unsigned int w, unsigned int h)
{
	struct v4l2_format fmt = { .type = q->type };
	unsigned int fourcc = V4L2_TYPE_IS_OUTPUT(q->type) ?
		V4L2_PIX_FMT_YUYV : V4L2_PIX_FMT_JPEG;

	fmt.fmt.pix.width = w;
	fmt.fmt.pix.height = h;
	fmt.fmt.pix.pixelformat = fourcc;
	fmt.fmt.pix.field = V4L2_FIELD_NONE;
	call(fd, VIDIOC_S_FMT, &fmt);
	if (fmt.fmt.pix.width != w || fmt.fmt.pix.height != h ||
	    fmt.fmt.pix.pixelformat != fourcc)
		fail("Device rejected the requested size or format");
}

static void map_queue(int fd, struct queue *q)
{
	struct v4l2_format fmt = { .type = q->type };
	struct v4l2_requestbuffers req = {
		.type = q->type, .memory = V4L2_MEMORY_MMAP, .count = 1,
	};
	struct v4l2_buffer buf = { .type = q->type, .memory = V4L2_MEMORY_MMAP };

	call(fd, VIDIOC_G_FMT, &fmt);
	q->capacity = fmt.fmt.pix.sizeimage;
	if (V4L2_TYPE_IS_OUTPUT(q->type) &&
	    fmt.fmt.pix.bytesperline != fmt.fmt.pix.width * 2)
		fail("Expected tightly packed YUYV");
	call(fd, VIDIOC_REQBUFS, &req);
	if (!req.count)
		fail("No buffers allocated");
	call(fd, VIDIOC_QUERYBUF, &buf);
	if (!q->capacity || buf.length < q->capacity)
		fail("Invalid buffer length");
	q->length = buf.length;
	q->data = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buf.m.offset);
	if (q->data == MAP_FAILED)
		check(-1, "mmap");
}

static void frame(int fd, struct queue *out, struct queue *cap,
		  const char *input, const char *output, int index)
{
	struct v4l2_buffer src = {
		.type = out->type, .memory = V4L2_MEMORY_MMAP,
		.bytesused = out->capacity, .field = V4L2_FIELD_NONE,
		.timestamp.tv_sec = index + 1,
	};
	struct v4l2_buffer dst = { .type = cap->type, .memory = V4L2_MEMORY_MMAP };
	struct pollfd pfd = { .fd = fd, .events = POLLIN };
	FILE *fp;
	int ret;

	fp = fopen(input, "rb");
	if (!fp)
		check(-1, input);
	if (fread(out->data, 1, out->capacity, fp) != out->capacity ||
	    fgetc(fp) != EOF || ferror(fp))
		fail("Input must contain exactly one packed YUYV frame");
	check(fclose(fp), "close input");

	call(fd, VIDIOC_QBUF, &dst);
	call(fd, VIDIOC_QBUF, &src);
	if (!index) {
		call(fd, VIDIOC_STREAMON, &cap->type);
		call(fd, VIDIOC_STREAMON, &out->type);
	}
	do {
		ret = poll(&pfd, 1, 5000);
	} while (ret < 0 && errno == EINTR);
	check(ret, "poll");
	if (!ret || !(pfd.revents & POLLIN))
		fail("Capture timed out or stopped");
	call(fd, VIDIOC_DQBUF, &dst);
	call(fd, VIDIOC_DQBUF, &src);
	if ((src.flags | dst.flags) & V4L2_BUF_FLAG_ERROR)
		fail("Encoding failed, discarding buffers");
	if (src.timestamp.tv_sec != index + 1 || src.timestamp.tv_usec ||
	    dst.timestamp.tv_sec != index + 1 || dst.timestamp.tv_usec ||
	    src.sequence != dst.sequence || dst.sequence != (unsigned int)index)
		fail("Returned frame metadata does not match the submitted frame");
	if (src.index || dst.index || src.bytesused != out->capacity ||
	    dst.bytesused < 4 || dst.bytesused > cap->capacity ||
	    memcmp(cap->data, "\xff\xd8", 2) ||
	    memcmp(cap->data + dst.bytesused - 2, "\xff\xd9", 2))
		fail("Invalid JPEG length or markers");

	fp = fopen(output, "wb");
	if (!fp)
		check(-1, output);
	if (fwrite(cap->data, 1, dst.bytesused, fp) != dst.bytesused)
		fail("Short write");
	check(fclose(fp), "close output");
	printf("%u: %s -> %s (%u bytes)\n", dst.sequence, input, output, dst.bytesused);
}

int main(int argc, char **argv)
{
	struct queue cap = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	struct queue out = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT };
	struct v4l2_capability info = { 0 };
	struct v4l2_control quality = { .id = V4L2_CID_JPEG_COMPRESSION_QUALITY };
	unsigned int w, h, required = V4L2_CAP_STREAMING | V4L2_CAP_VIDEO_M2M;
	int fd, i;

	if (argc < 7 || (argc - 5) % 2)
		fail("Usage: tinymjpeg-encode DEVICE WIDTH HEIGHT QUALITY INPUT.yuyv OUTPUT.jpg [INPUT.yuyv OUTPUT.jpg ...]");
	w = number(argv[2], 8192);
	h = number(argv[3], 8192);
	if (w % 16 || h % 8)
		fail("Width must be a multiple of 16 and height a multiple of 8");
	quality.value = number(argv[4], 100);
	fd = open(argv[1], O_RDWR | O_NONBLOCK);
	check(fd, argv[1]);
	call(fd, VIDIOC_QUERYCAP, &info);
	if ((info.device_caps & required) != required)
		fail("Expected a single-planar V4L2 M2M device with streaming support");
	set_format(fd, &cap, w, h);
	set_format(fd, &out, w, h);
	call(fd, VIDIOC_S_CTRL, &quality);
	map_queue(fd, &cap);
	map_queue(fd, &out);
	if (out.capacity != w * h * 2)
		fail("Unexpected YUYV size");
	for (i = 5; i < argc; i += 2)
		frame(fd, &out, &cap, argv[i], argv[i+1], (i - 5) / 2);
	call(fd, VIDIOC_STREAMOFF, &out.type);
	call(fd, VIDIOC_STREAMOFF, &cap.type);
	check(munmap(out.data, out.length), "munmap OUTPUT");
	check(munmap(cap.data, cap.length), "munmap CAPTURE");
	check(close(fd), "close device");
	return 0;
}
