/*
 * Camera test application
 *
 * Copyright (C) 2022 Renesas Electronics Corporation
 * Copyright (C) 2016-2017 Cogent Embedded, Inc. <source@cogentembedded.com>
 *
 * based on:
 *	V4L2 video capture example
 *	This program is provided with the V4L2 API
 *	see http://linuxtv.org/docs.php for more information
 *
 *	DRM-Howto
 *	https://github.com/dvdhrm/docs
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <time.h>

#include <getopt.h>		/* getopt_long() */

#include <fcntl.h>		/* low-level i/o */
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/sysmacros.h>
#include <sys/time.h>
#include <sys/mman.h>
#include <sys/ioctl.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#include <linux/videodev2.h>
#include <linux/media.h>
#include <linux/v4l2-subdev.h>
#include <linux/fb.h>

#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm/drm_fourcc.h>

#include <linux/cmemdrv.h>

#include <linux/dma-buf.h>
#include <linux/dma-heap.h>

#include <pthread.h>
#include <semaphore.h>

#include "opencv_helper.h"

#define CLEAR(x) memset(&(x), 0, sizeof(x))

//#define FIELD V4L2_FIELD_INTERLACED
#define FIELD V4L2_FIELD_NONE

enum io_method {
	IO_METHOD_READ,
	IO_METHOD_MMAP,
	IO_METHOD_USERPTR,
	IO_METHOD_DMABUF
};

struct buffer {
	void   *start;
	size_t	length;
	int fd; // dmabuf file descriptor
};

struct modeset_dev {
	struct modeset_dev *next;

	uint32_t width;
	uint32_t height;
	uint32_t stride;
	uint32_t size;
	uint32_t handle;
	uint8_t *map;

	drmModeModeInfo mode;
	uint32_t fb;
	uint32_t conn;
	uint32_t crtc;
	drmModeCrtc *saved_crtc;
};

struct fmt_info {
	char	 *name;
	uint32_t pixelformat;
	uint32_t fourcc;
	int		 cpp;
	int		 bpp;
};
struct fmt_info formats[] = {
    { .name = "raw8", .pixelformat = V4L2_PIX_FMT_SRGGB8, .fourcc = DRM_FORMAT_R8, .cpp = 1, .bpp = 8 },
    { .name = "grey", .pixelformat = V4L2_PIX_FMT_GREY, .fourcc = DRM_FORMAT_R8, .cpp = 1, .bpp = 8 },
    { .name = "raw10", .pixelformat = V4L2_PIX_FMT_SRGGB10,   .fourcc = DRM_FORMAT_R10, .cpp = 2, .bpp = 10 },
    { .name = "raw12", .pixelformat = V4L2_PIX_FMT_SRGGB12,   .fourcc = DRM_FORMAT_R12, .cpp = 2, .bpp = 12 },
    { .name = "raw14", .pixelformat = V4L2_PIX_FMT_SRGGB14,   .fourcc = DRM_FORMAT_R14, .cpp = 2, .bpp = 14 },
    { .name = "raw16", .pixelformat = V4L2_PIX_FMT_SRGGB16,   .fourcc = DRM_FORMAT_R16, .cpp = 2, .bpp = 16 },
    { .name = "raw20", .pixelformat = V4L2_PIX_FMT_SRGGB20,   .fourcc = DRM_FORMAT_R20, .cpp = 4, .bpp = 20 },
    { .name = "raw24", .pixelformat = V4L2_PIX_FMT_SRGGB24,   .fourcc = DRM_FORMAT_R24, .cpp = 4, .bpp = 24 },
    { .name = "raw28", .pixelformat = V4L2_PIX_FMT_SRGGB28,   .fourcc = DRM_FORMAT_R28, .cpp = 4, .bpp = 28 },
    { .name = "uyvy", .pixelformat = V4L2_PIX_FMT_UYVY,   .fourcc = DRM_FORMAT_UYVY, .cpp = 2, .bpp = 16 },
    { .name = "yuyv", .pixelformat = V4L2_PIX_FMT_YUYV,   .fourcc = DRM_FORMAT_YUYV, .cpp = 2, .bpp = 16 },
    { .name = "rgb565", .pixelformat = V4L2_PIX_FMT_RGB565,   .fourcc = DRM_FORMAT_RGB565, .cpp = 2, .bpp = 16 },
    { .name = "rgb32", .pixelformat = V4L2_PIX_FMT_XBGR32,   .fourcc = DRM_FORMAT_XRGB8888, .cpp = 4, .bpp = 32 },
    { .name = "nv12", .pixelformat = V4L2_PIX_FMT_NV12,   .fourcc = DRM_FORMAT_NV12, .cpp = 3/2, .bpp = 16 },
    { .name = "nv16", .pixelformat = V4L2_PIX_FMT_NV16,   .fourcc = DRM_FORMAT_NV16, .cpp = 2, .bpp = 16 }
};


static struct modeset_dev *modeset_list = NULL;
static struct fmt_info output = { 0 };

#define N_DEVS_MAX	16
static char		n_devs = 1;
static char		   *dev_name[N_DEVS_MAX] = {"/dev/video0","/dev/video1","/dev/video2","/dev/video3","/dev/video4","/dev/video5","/dev/video6","/dev/video7","/dev/video8","/dev/video9","/dev/video10","/dev/video11","/dev/video12","/dev/video13","/dev/video14","/dev/video15"};
static char		   *fbdev_name;
static char		   *drmdev_name;
static enum io_method	io = IO_METHOD_MMAP;
//static enum io_method	  io = IO_METHOD_USERPTR;
static int		fd[N_DEVS_MAX] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
static int		fbfd = -1;
static int dmabuf_heap_fd = -1;
struct buffer	   *buffers[N_DEVS_MAX];
static unsigned int	n_buffers[N_DEVS_MAX];
static int		out_buf = 0, out_fb = 0;
static char		*format_name;
static int		frame_count = 70;
static int		fps_count = 0;
static int		framerate = 0;
static int		timeout = 60; // secs
static int		LEFT = 0;
static int		TOP = 0;
static int		WIDTH = 3840;
static int		HEIGHT = 2160;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static long int screensize = 0;
static char *fbmem = 0;
static int start_dev = 0;

unsigned long frame_size = 0;

/* Double buffer shared by capture and processing threads. frame_lock only
 * protects the slot bookkeeping below, never a memcpy or process_image(), so
 * the capture thread is never blocked while a frame is being processed. */
struct frame_slot {
	char	*data;
	int	dev;
	char	filename[80];	/* output file of this frame */
};
static struct frame_slot frame_slots[2];
static int ready_slot = -1;	/* newest complete frame, not yet taken */
static int proc_slot = -1;	/* slot being processed */

pthread_mutex_t frame_lock = PTHREAD_MUTEX_INITIALIZER;
sem_t sem;

int cmem;
#define N_BUFFERS_MAX	   32
static char		   *cmem_name[N_BUFFERS_MAX] = {"/dev/cmem0","/dev/cmem1","/dev/cmem2","/dev/cmem3","/dev/cmem4","/dev/cmem5","/dev/cmem6","/dev/cmem7",
							"/dev/cmem8","/dev/cmem9","/dev/cmem10","/dev/cmem11","/dev/cmem12","/dev/cmem13","/dev/cmem14","/dev/cmem15",
							"/dev/cmem16","/dev/cmem17","/dev/cmem18","/dev/cmem19","/dev/cmem20","/dev/cmem21","/dev/cmem22","/dev/cmem23",
							"/dev/cmem24","/dev/cmem25","/dev/cmem26","/dev/cmem27","/dev/cmem28","/dev/cmem29","/dev/cmem30","/dev/cmem31"};

FILE *g_fp;
unsigned char *g_dst = NULL;
unsigned char *g_temp = NULL;

static void errno_exit(const char *s)
{
	fprintf(stderr, "%s error %d, %s\n", s, errno, strerror(errno));
	exit(EXIT_FAILURE);
}

static int xioctl(int fh, int request, void *arg)
{
	int r;

	do {
		r = ioctl(fh, request, arg);
	} while (-1 == r && EINTR == errno);

	return r;
}

static inline unsigned long uSecElapsed(struct timeval *t2, struct timeval *t1)
{
	return (t2->tv_sec - t1->tv_sec) * 1000000 + t2->tv_usec - t1->tv_usec;
}

struct fps_stat {
	unsigned frames;
	struct timeval frame_time;
	unsigned long usec;
};

static void fps_update(struct fps_stat *st, const char *label, int dev)
{
	struct timeval t;

	gettimeofday(&t, NULL);
	st->usec += st->frames++ ? uSecElapsed(&t, &st->frame_time) : 0;
	st->frame_time = t;
	if (st->usec >= 1000000) {
		unsigned fps = ((unsigned long long)st->frames * 10000000 + st->usec - 1) / st->usec;
		fprintf(stderr, "%s %s FPS: %3u.%1u\n", dev_name[dev], label, fps / 10, fps % 10);
		st->usec = 0;
		st->frames = 0;
	}
}

/* Frames received from the driver (capture thread) */
static void fpsCount(int dev)
{
	static struct fps_stat stat[N_DEVS_MAX];

	fps_update(&stat[dev - start_dev], "capture", dev);
}

/* Frames actually processed/displayed (processing thread) */
static void procFpsCount(int dev)
{
	static struct fps_stat stat[N_DEVS_MAX];

	fps_update(&stat[dev - start_dev], "process", dev);
}

static inline void yuv_to_rgb32(unsigned short y,
				unsigned short u,
				unsigned short v,
				unsigned char *rgb)
{
	register int r,g,b;

	y = y >> 2;
	u = u >> 2;
	v = v >> 2;

	r = (1192 * (y - 16) + 1634 * (v - 128) ) >> 10;
	g = (1192 * (y - 16) - 833 * (v - 128) - 400 * (u -128) ) >> 10;
	b = (1192 * (y - 16) + 2066 * (u - 128) ) >> 10;

	r = r > 255 ? 255 : r < 0 ? 0 : r;
	g = g > 255 ? 255 : g < 0 ? 0 : g;
	b = b > 255 ? 255 : b < 0 ? 0 : b;

	*rgb++ = b; //B
	*rgb++ = g; //G
	*rgb++ = r; //R
	*rgb   = 0; //A
}

void cmem_init() {
	int ret;
	char const rmmod_cmemdrv[14] = "rmmod cmemdrv";
	char const *insmod_cmemdrv = "modprobe cmemdrv bsize=7833600,7833600,7833600,7833600,7833600,7833600,7833600,7833600,"
								"7833600,7833600,7833600,7833600,7833600,7833600,7833600,7833600,"
								"7833600,7833600,7833600,7833600,7833600,7833600,7833600,7833600,"
								"7833600,7833600,7833600,7833600,7833600,7833600,7833600,7833600";
	/* Run the command (in Linux console) to remove cmem driver */
	ret = system(rmmod_cmemdrv);
	if (ret)
		fprintf(stderr, "Failed to rmmod cmemdrv\n");
	/* Run the command (in Linux console) to insert cmem driver with 32 areas*/
	ret = system(insmod_cmemdrv);
	if (ret)
		fprintf(stderr, "Failed to modprobe cmemdrv\n");
}

#ifdef ENABLE_CMEM_AREA_INIT
void cmem_area_init(int cmem_fd, void *address, size_t size)
{
	struct mem_mlock lock;

	memset(address, 0, size);

	lock.offset = 0;
	lock.size = size;
	lock.dir = IOCTL_FROM_CPU_TO_DEV; /* cache clean */
	ioctl(cmem_fd, M_LOCK, (void *)&lock);

	lock.dir = IOCTL_FROM_DEV_TO_CPU; /* cache invalidate */
	ioctl(cmem_fd, M_UNLOCK, (void *)&lock);
}
#endif /* ENABLE_CMEM_AREA_INIT */

int cmem_alloc(size_t size, off_t offset, unsigned int *phard_addr, void **puser_virt_addr) {
	struct mem_info ioinfo;
	unsigned int hard_addr;
	void *virt_addr;

	int cmem_fd = open(cmem_name[cmem], O_RDWR | O_SYNC);
	if (cmem_fd < 0) {
		return -1;
	}

	ioctl(cmem_fd, GET_PHYS_ADDR, (void *)&ioinfo);
	hard_addr = ioinfo.phys_addr;
	virt_addr = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, cmem_fd, offset);

#ifdef ENABLE_CMEM_AREA_INIT
	cmem_area_init(cmem_fd, virt_addr, size);
#endif /* ENABLE_CMEM_AREA_INIT */

	*phard_addr = hard_addr;
	*puser_virt_addr = virt_addr;

	cmem++;

	return 0;
}

static int dmabuf_heap_open()
{
	int i;
	static const char *heap_names[] = { "/dev/dma_heap/linux,cma@a2600000", "/dev/dma_heap/system" };

	for(i = 0; i < 2; i++)
	{
		int fd = open(heap_names[i], O_RDWR, 0);

		if(fd >= 0)
			return fd;
	}

	return -1;
}

static void dmabuf_heap_close(int heap_fd)
{
	close(heap_fd);
}

static int dmabuf_heap_alloc(int heap_fd, const char *name, size_t size)
{
	struct dma_heap_allocation_data alloc = { 0 };

	alloc.len = size;
	alloc.fd_flags = O_CLOEXEC | O_RDWR;

	if(ioctl(heap_fd, DMA_HEAP_IOCTL_ALLOC, &alloc) < 0)
		return -1;

	if(name)
		ioctl(alloc.fd, DMA_BUF_SET_NAME, name);

	return alloc.fd;
}

static int dmabuf_sync(int buf_fd, bool start)
{
	struct dma_buf_sync sync = { 0 };

	sync.flags = (start ? DMA_BUF_SYNC_START : DMA_BUF_SYNC_END) | DMA_BUF_SYNC_RW;

	do
	{
		if(ioctl(buf_fd, DMA_BUF_IOCTL_SYNC, &sync) == 0)
			return 0;
	} while((errno == EINTR) || (errno == EAGAIN));

	return -1;
}

static void Conv_ARGB88882RGB888(unsigned char *argb8888, unsigned char *xrgb8888, int width, int height) {
	int x,y;
	unsigned char r,g,b;

	//! output color data
	for (y = 0; y < height; y++) {
		for (x=0; x < width; x++) {
			//A = (argb8888[3] & 0xFF);
			r = (argb8888[2] & 0xFF);
			g = (argb8888[1] & 0xFF);
			b = (argb8888[0] & 0xFF);

			// PPM have RGB
			*(xrgb8888 + 0) = r;
			*(xrgb8888 + 1) = g;
			*(xrgb8888 + 2) = b;

			argb8888 += 4;
			xrgb8888 += 3;
		}
	}
}

static int is_raw_format(const char *name)
{
	return !strncmp(name, "raw", 3) || !strcmp(name, "grey");
}

static void process_image(const void *p, int size, int dev,
				const char *cur_filename)
{
	int index = dev - start_dev;

	if (out_buf) {
		if (strcmp(output.name, "rgb32") != 0 && !is_raw_format(output.name)) {
			fprintf(stderr, "format not supported to output to file\n");
			return;
		}

		g_fp = fopen(cur_filename, "wb");
		if (!g_fp) {
			perror(cur_filename);
			return;
		}

		char *buf = (char *)p;
		int g_size = 0;
		int g_srcsize = size; /* actual captured size, may differ from WIDTH*HEIGHT*cpp due to line stride/alignment */

		g_temp = (unsigned char *)malloc(sizeof(unsigned char) * g_srcsize);

		if (strcmp(output.name, "rgb32") == 0) {
			fprintf(g_fp, "P6\n");//! type
			fprintf(g_fp, "%d %d\n", WIDTH, HEIGHT); //! width & height
			fprintf(g_fp, "255 ");//! tone
		}

		fprintf(stderr, "copying a image!\n");
		memcpy(g_temp, buf, size);

		if (strcmp(output.name, "rgb32") == 0) {
			g_size = (WIDTH * HEIGHT) * 3;	/* size of output RGB888 */
			g_dst = (unsigned char *)malloc(sizeof(unsigned char) * g_size);
			Conv_ARGB88882RGB888(g_temp, g_dst, WIDTH, HEIGHT);
			free(g_temp);
		} else {
			g_size = g_srcsize;	/* output got the same size with input */
			g_dst = g_temp;
		}

		fprintf(stderr, "writing a image!\n");
		fwrite(g_dst, sizeof(unsigned char), g_size, g_fp);
		fclose(g_fp);
		g_fp = NULL;

		if (g_dst)
			free(g_dst);
	}

	if (out_fb) {
		if (strcmp(output.name, "rgb32") == 0 || is_raw_format(output.name)) {
			int offset = (WIDTH*4)*(index%(n_devs > 4 ? 4 : 2)) + (HEIGHT*modeset_list->stride)*(index/(n_devs > 4 ? 4 : 2));
			unsigned char *fbp = (unsigned char *)modeset_list->map + offset;

			/* Convert directly into the framebuffer: no temp buffer or row copies */
			convert_bayer_to_rgb((char *)p, WIDTH, HEIGHT, output.bpp,
					!strcmp(output.name, "grey") ? BAYER_GREY : BAYER_RGGB,
					(char *)fbp, modeset_list->stride);

		} else if (strcmp(output.name, "uyvy") == 0) {
			/* for UYVY from camera: covert UYVY to RGB32 */
			int i, j;
			unsigned char *fbp = (unsigned char *)fbmem;
			char *buf = (char *)p;
			unsigned short Y1, Y2, U, V;

			// assume bpp = 32
			for (i = 0; i < HEIGHT; i++) {
				for (j = 0; j < WIDTH*4; j+=4) {
					U = (buf[j + 1] << 8) + buf[j + 0];
					Y1 = (buf[j + 3] << 8) + buf[j + 2];
					V = (buf[j + 5] << 8) + buf[j + 4];
					Y2 = (buf[j + 7] << 8) + buf[j + 6];

					yuv_to_rgb32(Y1, U, V, &fbp[2*j]);
					yuv_to_rgb32(Y2, U, V, &fbp[2*(j + 2)]);
				}

				fbp += finfo.line_length;
				buf += (WIDTH*2);
			}
		} else {
			fprintf(stderr, "format not supported to stream to Framebuffer\n");
		}
	}
}

static int frame_begin(void)
{
	int slot;

	pthread_mutex_lock(&frame_lock);
	/* Any slot not being processed; overwrite an unconsumed ready frame. */
	slot = (proc_slot == 0) ? 1 : 0;
	if (ready_slot == slot)
		ready_slot = -1;
	pthread_mutex_unlock(&frame_lock);

	return slot;
}

static void frame_end(int slot, int dev, const char *filename)
{
	frame_slots[slot].dev = dev;
	strcpy(frame_slots[slot].filename, filename);

	pthread_mutex_lock(&frame_lock);
	ready_slot = slot;
	pthread_mutex_unlock(&frame_lock);
}

static int read_frame(int dev, int count)
{
	struct v4l2_buffer buf;
	unsigned int i;
	int index = dev - start_dev;
	char filename[80] = "";

	if (out_buf) {
		time_t current_time = 0;
		char *extension = "";

		time(&current_time);

		if (strcmp(output.name, "rgb32") == 0) {
			extension = "ppm";

		} else if (is_raw_format(output.name)) {
			extension = "raw";
		}
		else {
			fprintf(stderr, "format not supported to output to file\n");
			return 0;
		}

		snprintf(filename, sizeof(filename), "cap_%ld_video%d_%s_l%d_t%d_%dx%d_frame%d.%s", current_time, dev, output.name, LEFT, TOP, WIDTH, HEIGHT, count, extension);
		fprintf(stderr, "File name: %s\n", filename);
	}

	switch (io) {
		case IO_METHOD_READ:
			if (-1 == read(fd[dev], (buffers[index])[0].start, (buffers[index])[0].length)) {
				switch (errno) {
					case EAGAIN:
						return 0;
					case EIO:
						/* Could ignore EIO, see spec. */
						/* fall through */
					default:
						errno_exit("read");
				}
			}

			if (frame_size == (buffers[index])[0].length) {
				int slot = frame_begin();

				memcpy(frame_slots[slot].data, (buffers[index])[0].start, frame_size);
				frame_end(slot, dev, filename);
			} else {
				fprintf(stderr, "frame size mismatch: expected %lu, got %zu\n", frame_size, (buffers[index])[0].length);
			}

			break;

		case IO_METHOD_MMAP:
			CLEAR(buf);

			buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
			buf.memory = V4L2_MEMORY_MMAP;

			if (-1 == xioctl(fd[dev], VIDIOC_DQBUF, &buf)) {
				switch (errno) {
					case EAGAIN:
						return 0;
					case EIO:
						/* Could ignore EIO, see spec. */
						/* fall through */
					default:
						errno_exit("VIDIOC_DQBUF");
				}
			}
			assert(buf.index < n_buffers[index]);

			if (frame_size == buf.bytesused) {
				int slot = frame_begin();

				memcpy(frame_slots[slot].data, (buffers[index])[buf.index].start, frame_size);
				frame_end(slot, dev, filename);
			} else {
				fprintf(stderr, "frame size mismatch: expected %lu, got %u\n", frame_size, buf.bytesused);
			}

			if (-1 == xioctl(fd[dev], VIDIOC_QBUF, &buf))
				errno_exit("VIDIOC_QBUF");
			break;

		case IO_METHOD_USERPTR:
			CLEAR(buf);

			buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
			buf.memory = V4L2_MEMORY_USERPTR;

			if (-1 == xioctl(fd[dev], VIDIOC_DQBUF, &buf)) {
				switch (errno) {
					case EAGAIN:
						return 0;
					case EIO:
						/* Could ignore EIO, see spec. */
						/* fall through */
					default:
						errno_exit("VIDIOC_DQBUF");
				}
			}

			for (i = 0; i < n_buffers[index]; ++i)
				if (buf.m.userptr == (unsigned long)(buffers[index])[i].start
					&& buf.length == (buffers[index])[i].length)
					break;

			assert(i < n_buffers[index]);

			if (frame_size == buf.bytesused) {
				int slot = frame_begin();

				memcpy(frame_slots[slot].data, (void *)buf.m.userptr, frame_size);
				frame_end(slot, dev, filename);
			} else {
				fprintf(stderr, "frame size mismatch: expected %lu, got %u\n", frame_size, buf.bytesused);
			}

			if (-1 == xioctl(fd[dev], VIDIOC_QBUF, &buf))
				errno_exit("VIDIOC_QBUF");
			break;
		case IO_METHOD_DMABUF:
			CLEAR(buf);

			/* dequeue a buffer */
			buf.memory = V4L2_MEMORY_DMABUF;
			buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;

			if (-1 == xioctl(fd[dev], VIDIOC_DQBUF, &buf))
				errno_exit("VIDIOC_DQBUF");

			if (frame_size == buf.bytesused) {
				int slot = frame_begin();

				dmabuf_sync((buffers[index])[buf.index].fd, true);
				memcpy(frame_slots[slot].data, (buffers[index])[buf.index].start, frame_size);
				dmabuf_sync((buffers[index])[buf.index].fd, false);
				frame_end(slot, dev, filename);
			} else {
				fprintf(stderr, "frame size mismatch: expected %lu, got %u\n", frame_size, buf.bytesused);
			}

			/* enqueue a buffer */
			if (-1 == xioctl(fd[dev], VIDIOC_QBUF, &buf))
				errno_exit("VIDIOC_QBUF");
			break;
	}

	if (fps_count)
		fpsCount(dev);

	return 1;
}

#define max(a,b) (a>b?a:b)

/* Set by capture_thread, polled by processing_thread */
static atomic_bool done_flag = false;

void *capture_thread(void *arg) {
	unsigned int count = frame_count;
	int dev = 0;
	fd_set fds;
	struct timeval tv;
	int r;

	/* Give time to queue buffers at start streaming by VIN module */
//	  usleep(34000*3);
	while (count-- > 0) {
		for (;;) {
			FD_ZERO(&fds);

			for (dev = start_dev; dev < start_dev+n_devs; dev++)
				if (fd[dev] >= 0)
					FD_SET(fd[dev], &fds);
			/* Timeout. */
			tv.tv_sec = timeout;
			tv.tv_usec = 0;

			r = select(max(max(max(max(fd[0],fd[1]), max(fd[2],fd[3])), max(max(fd[4],fd[5]), max(fd[6],fd[7]))), max(max(max(fd[8],fd[9]), max(fd[10],fd[11])), max(max(fd[12],fd[13]), max(fd[14],fd[15])))) + 1, &fds, NULL, NULL, &tv);

			if (-1 == r) {
				if (EINTR == errno)
					continue;
				errno_exit("select");
			}

			if (0 == r) {
				fprintf(stderr, "select timeout\n");
				exit(EXIT_FAILURE);
			}

			r = 0;
			for (dev = start_dev; dev < start_dev+n_devs; dev++) {
				if (fd[dev] >= 0 && FD_ISSET(fd[dev], &fds))
					r += read_frame(dev, frame_count - count);
			}
			if (r) {
				sem_post(&sem);  // wake up processing_thread
				break;
			}
			/* EAGAIN - continue select loop. */
		}
	}
	atomic_store(&done_flag, true);

    return NULL;
}

void *processing_thread(void *arg) {
	for (;;) {
		struct timespec ts;
		int slot;

		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_nsec += 50 * 1000 * 1000;
		if (ts.tv_nsec >= 1000000000) {
			ts.tv_sec++;
			ts.tv_nsec -= 1000000000;
		}

		/* Keep going until capture_thread is done and nothing is pending,
		 * so the last frame(s) are not lost. */
		if (sem_timedwait(&sem, &ts)) {
			if (atomic_load(&done_flag))
				break;
			continue;
		}

		pthread_mutex_lock(&frame_lock);
		slot = ready_slot;
		ready_slot = -1;
		proc_slot = slot;
		pthread_mutex_unlock(&frame_lock);

		if (slot < 0)
			continue;

		process_image(frame_slots[slot].data, frame_size,
			      frame_slots[slot].dev, frame_slots[slot].filename);

		if (fps_count)
			procFpsCount(frame_slots[slot].dev);

		pthread_mutex_lock(&frame_lock);
		proc_slot = -1;
		pthread_mutex_unlock(&frame_lock);
	}

    return NULL;
}

static void mainloop(int start_dev)
{
	pthread_t cap_tid, proc_tid;
	sem_init(&sem, 0, 0);

	/* frame_size was already set by init_device() from the driver-negotiated
	* fmt.fmt.pix.sizeimage; just allocate the shared buffer here. */
	frame_slots[0].data = malloc(frame_size);
	frame_slots[1].data = malloc(frame_size);
	if (!frame_slots[0].data || !frame_slots[1].data) {
		fprintf(stderr, "Out of memory\n");
		exit(EXIT_FAILURE);
	}

	pthread_create(&cap_tid, NULL, capture_thread, NULL);
	pthread_create(&proc_tid, NULL, processing_thread, NULL);

	pthread_join(cap_tid, NULL);
	pthread_join(proc_tid, NULL);

	sem_destroy(&sem);
}

static void stop_capturing(int dev)
{
	enum v4l2_buf_type type;

	switch (io) {
		case IO_METHOD_READ:
			/* Nothing to do. */
			break;

		case IO_METHOD_MMAP:
		case IO_METHOD_USERPTR:
		case IO_METHOD_DMABUF:
			type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
			if (-1 == xioctl(fd[dev], VIDIOC_STREAMOFF, &type))
				errno_exit("VIDIOC_STREAMOFF");
			break;
	}
}

static int streamon_failed(int dev)
{
	fprintf(stderr, "%s: VIDIOC_STREAMON error %d, %s: skip this camera\n",
		dev_name[dev], errno, strerror(errno));
	return -1;
}

static int start_capturing(int dev)
{
	unsigned int i;
	enum v4l2_buf_type type;
	int index = dev - start_dev;

	switch (io) {
		case IO_METHOD_READ:
			/* Nothing to do. */
			break;

		case IO_METHOD_MMAP:
			for (i = 0; i < n_buffers[index]; ++i) {
				struct v4l2_buffer buf;

				CLEAR(buf);
				buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
				buf.memory = V4L2_MEMORY_MMAP;
				buf.index = i;

				if (-1 == xioctl(fd[dev], VIDIOC_QBUF, &buf))
					errno_exit("VIDIOC_QBUF");
			}
			type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
			if (-1 == xioctl(fd[dev], VIDIOC_STREAMON, &type))
				return streamon_failed(dev);
			break;

		case IO_METHOD_USERPTR:
			for (i = 0; i < n_buffers[index]; ++i) {
				struct v4l2_buffer buf;

				CLEAR(buf);
				buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
				buf.memory = V4L2_MEMORY_USERPTR;
				buf.index = i;
				buf.m.userptr = (unsigned long)(buffers[index])[i].start;
				buf.length = (buffers[index])[i].length;

				if (-1 == xioctl(fd[dev], VIDIOC_QBUF, &buf))
					errno_exit("VIDIOC_QBUF");
			}
			type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
			if (-1 == xioctl(fd[dev], VIDIOC_STREAMON, &type))
				return streamon_failed(dev);
			break;
		case IO_METHOD_DMABUF:
			/* enque dmabufs into v4l2 device */
			for(i = 0; i < n_buffers[index]; ++i)
			{
				struct v4l2_buffer buf;

				CLEAR(buf);

				buf.index = i;
				buf.memory = V4L2_MEMORY_DMABUF;
				buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
				buf.m.fd = (buffers[index])[i].fd;
				if(-1 == xioctl(fd[dev], VIDIOC_QBUF, &buf))
					errno_exit("VIDIOC_QBUF");
			}

			/* start v4l2 device */
			type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
			if (-1 == xioctl(fd[dev], VIDIOC_STREAMON, &type))
				return streamon_failed(dev);

			break;
	}

	return 0;
}

static void uninit_device(int dev)
{
	unsigned int i;
	int index = dev - start_dev;

	switch (io) {
		case IO_METHOD_READ:
			free((buffers[index])[0].start);
			break;

		case IO_METHOD_MMAP:
			for (i = 0; i < n_buffers[index]; ++i)
				if (-1 == munmap((buffers[index])[i].start, (buffers[index])[i].length))
					errno_exit("munmap");
			break;

		case IO_METHOD_USERPTR:
			for (i = 0; i < n_buffers[index]; ++i)
				if (-1 == munmap((buffers[index])[i].start, (buffers[index])[i].length))
					errno_exit("munmap");
			break;
		case IO_METHOD_DMABUF:
			for (i = 0; i < n_buffers[index]; ++i) {
				if (-1 == munmap((buffers[index])[i].start, (buffers[index])[i].length))
					errno_exit("munmap");
			}
			close(dmabuf_heap_fd);
			break;
	}

	free(buffers[index]);
}

static void init_read(unsigned int buffer_size, int dev)
{
	int index = dev - start_dev;
	buffers[index] = calloc(1, sizeof(*buffers[index]));

	if (!buffers[index]) {
		fprintf(stderr, "Out of memory\n");
		exit(EXIT_FAILURE);
	}

	(buffers[index])[0].length = buffer_size;
	(buffers[index])[0].start = malloc(sizeof(unsigned char) * buffer_size);

	if (!(buffers[index])[0].start) {
		fprintf(stderr, "Out of memory\n");
		exit(EXIT_FAILURE);
	}
}

static void init_mmap(int dev)
{
	struct v4l2_requestbuffers req;
	int index = dev - start_dev;

	CLEAR(req);

	req.count = 7;
	req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	req.memory = V4L2_MEMORY_MMAP;

	if (-1 == xioctl(fd[dev], VIDIOC_REQBUFS, &req)) {
		if (EINVAL == errno) {
			fprintf(stderr, "%s does not support "
				 "memory mapping\n", dev_name[dev]);
			exit(EXIT_FAILURE);
		} else {
			errno_exit("VIDIOC_REQBUFS");
		}
	}

	if (req.count < 2) {
		fprintf(stderr, "Insufficient buffer memory on %s\n",
			 dev_name[dev]);
		exit(EXIT_FAILURE);
	}

	buffers[index] = calloc(req.count, sizeof(*buffers[index]));

	if (!buffers[index]) {
		fprintf(stderr, "Out of memory\n");
		exit(EXIT_FAILURE);
	}

	for (n_buffers[index] = 0; n_buffers[index] < req.count; ++n_buffers[index]) {
		struct v4l2_buffer buf;

		CLEAR(buf);

		buf.type	= V4L2_BUF_TYPE_VIDEO_CAPTURE;
		buf.memory	= V4L2_MEMORY_MMAP;
		buf.index	= n_buffers[index];

		if (-1 == xioctl(fd[dev], VIDIOC_QUERYBUF, &buf))
			errno_exit("VIDIOC_QUERYBUF");

		(buffers[index])[n_buffers[index]].length = buf.length;
		(buffers[index])[n_buffers[index]].start =
			mmap(NULL /* start anywhere */,
				  buf.length,
				  PROT_READ | PROT_WRITE /* required */,
				  MAP_SHARED /* recommended */,
				  fd[dev], buf.m.offset);

		if (MAP_FAILED == (buffers[index])[n_buffers[index]].start)
			errno_exit("mmap");
	}
}

static void init_userp(unsigned int buffer_size, int dev)
{
	struct v4l2_requestbuffers req;
	int ret;
	unsigned int hard_addr;
	int index = dev - start_dev;

	CLEAR(req);

	req.count  = 4;
	req.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	req.memory = V4L2_MEMORY_USERPTR;

	if (-1 == xioctl(fd[dev], VIDIOC_REQBUFS, &req)) {
		if (EINVAL == errno) {
			fprintf(stderr, "%s does not support "
				 "user pointer i/o\n", dev_name[dev]);
			exit(EXIT_FAILURE);
		} else {
			errno_exit("VIDIOC_REQBUFS");
		}
	}

	buffers[index] = calloc(4, sizeof(*buffers[index]));

	if (!buffers[index]) {
		fprintf(stderr, "Out of memory\n");
		exit(EXIT_FAILURE);
	}

	for (n_buffers[index] = 0; n_buffers[index] < 4; ++n_buffers[index]) {
		(buffers[index])[n_buffers[index]].length = buffer_size;
		ret = cmem_alloc(buffer_size, 0, &hard_addr, &(buffers[index])[n_buffers[index]].start);
		fprintf(stderr, "mapping %s into buffer%d of dev%d (physical address 0x%x; vitural address 0x%lx)\n", cmem_name[cmem-1], n_buffers[index], dev, hard_addr, (unsigned long)(buffers[index])[n_buffers[index]].start);
		if (ret != 0)
			fprintf(stderr, "Cannot open cmem\n");

		if (!(buffers[index])[n_buffers[index]].start) {
			fprintf(stderr, "Out of memory\n");
			exit(EXIT_FAILURE);
		}
	}
}

static void init_dmabuf(int dev)
{
	int index = dev - start_dev;
	struct v4l2_requestbuffers rqbufs;

	/* request buffers from v4l2 device */
	CLEAR(rqbufs);
	rqbufs.count = 7;
	rqbufs.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	rqbufs.memory = V4L2_MEMORY_DMABUF;

	if(-1 == xioctl(fd[dev], VIDIOC_REQBUFS, &rqbufs))
	{
		fprintf(stderr, "VIDIOC_REQBUFS: %s\n", strerror(errno));
		exit(EXIT_FAILURE);
	}

	if(rqbufs.count < 7)
	{
		fprintf(stderr, "VIDIOC_REQBUFS: too few buffers\n");
		exit(EXIT_FAILURE);
	}

	buffers[index] = calloc(rqbufs.count, sizeof(*buffers[index]));
	if (!buffers[index]) {
		fprintf(stderr, "Out of memory\n");
		exit(EXIT_FAILURE);
	}

	dmabuf_heap_fd = dmabuf_heap_open();
	if(dmabuf_heap_fd < 0)
	{
		fprintf(stderr, "Could not open dmabuf-heap\n");
		exit(EXIT_FAILURE);
	}

	/* allocate and map dmabufs */
	for(n_buffers[index] = 0; n_buffers[index] < rqbufs.count; ++n_buffers[index])
	{
		struct v4l2_buffer buf;

		CLEAR(buf);

		buf.type	= V4L2_BUF_TYPE_VIDEO_CAPTURE;
		buf.memory	= V4L2_MEMORY_DMABUF;
		buf.index	= n_buffers[index];

		if (-1 == xioctl(fd[dev], VIDIOC_QUERYBUF, &buf))
			errno_exit("VIDIOC_QUERYBUF");

		(buffers[index])[n_buffers[index]].length = buf.length;
		(buffers[index])[n_buffers[index]].fd = dmabuf_heap_alloc(dmabuf_heap_fd, NULL, buf.length);
		if((buffers[index])[n_buffers[index]].fd < 0)
		{
			fprintf(stderr, "Failed to alloc dmabuf for %d\n", n_buffers[index]);
			exit(EXIT_FAILURE);
		}

		(buffers[index])[n_buffers[index]].start =
			mmap(NULL,
				  buf.length,
				  PROT_READ | PROT_WRITE /* required */,
				  MAP_SHARED /* recommended */,
				  (buffers[index])[n_buffers[index]].fd, buf.m.offset);
		if((buffers[index])[n_buffers[index]].start == MAP_FAILED)
		{
			fprintf(stderr, "Failed to map dmabuf %d\n", n_buffers[index]);
			exit(EXIT_FAILURE);
		}
	}
}

static void init_device(int dev)
{
	struct v4l2_capability cap;
	struct v4l2_cropcap cropcap;
	struct v4l2_crop crop;
	struct v4l2_format fmt;

	if (-1 == xioctl(fd[dev], VIDIOC_QUERYCAP, &cap)) {
		if (EINVAL == errno) {
			fprintf(stderr, "%s is no V4L2 device\n",
				 dev_name[dev]);
			exit(EXIT_FAILURE);
		} else {
			errno_exit("VIDIOC_QUERYCAP");
		}
	}

	if (!(cap.capabilities & V4L2_CAP_VIDEO_CAPTURE)) {
		fprintf(stderr, "%s is no video capture device\n",
			 dev_name[dev]);
		exit(EXIT_FAILURE);
	}

	switch (io) {
		case IO_METHOD_READ:
			if (!(cap.capabilities & V4L2_CAP_READWRITE)) {
				fprintf(stderr, "%s does not support read i/o\n",
					 dev_name[dev]);
				exit(EXIT_FAILURE);
			}
			break;

		case IO_METHOD_MMAP:
		case IO_METHOD_USERPTR:
		case IO_METHOD_DMABUF:
			if (!(cap.capabilities & V4L2_CAP_STREAMING)) {
				fprintf(stderr, "%s does not support streaming i/o\n",
					 dev_name[dev]);
				exit(EXIT_FAILURE);
			}
			break;
	}


	/* Select video input, video standard and tune here. */
	CLEAR(cropcap);
	cropcap.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	if (0 == xioctl(fd[dev], VIDIOC_CROPCAP, &cropcap)) {
		crop.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		crop.c = cropcap.defrect; /* reset to default */

		crop.c.left = LEFT;
		crop.c.top = TOP;
		crop.c.width = WIDTH;
		crop.c.height = HEIGHT;

		if (-1 == xioctl(fd[dev], VIDIOC_S_CROP, &crop)) {
			switch (errno) {
				case EINVAL:
					/* Cropping not supported. */
					break;
				default:
					/* Errors ignored. */
					break;
			}
		}
	} else {
		/* Errors ignored. */
	}

	if (framerate) {
		struct v4l2_streamparm parm;

		parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		if (-1 == xioctl(fd[dev], VIDIOC_G_PARM, &parm))
			errno_exit("VIDIOC_G_PARM");

		parm.parm.capture.timeperframe.numerator = 1;
		parm.parm.capture.timeperframe.denominator = framerate;
		if (-1 == xioctl(fd[dev], VIDIOC_S_PARM, &parm))
			errno_exit("VIDIOC_S_PARM");
	}

	CLEAR(fmt);

	fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	fmt.fmt.pix.width  = WIDTH;
	fmt.fmt.pix.height = HEIGHT;
	fmt.fmt.pix.field  = FIELD;

	int found = 0;
	for (int i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
		if (strcmp(format_name, formats[i].name) == 0) {
			output = formats[i];
			found = 1;
			break;
		}
	}
	
	if (!found) {
		/* Preserve original settings as set by v4l2-ctl for example */
		if (-1 == xioctl(fd[dev], VIDIOC_G_FMT, &fmt))
			errno_exit("VIDIOC_G_FMT");
	}

	fmt.fmt.pix.pixelformat = output.pixelformat;

	if (-1 == xioctl(fd[dev], VIDIOC_S_FMT, &fmt))
		errno_exit("VIDIOC_S_FMT");

	/* Use the size actually negotiated by the driver (it may differ from
	 * WIDTH * HEIGHT * output.cpp due to line stride/alignment, which is
	 * the case for raw12 on some drivers) instead of assuming a formula. */
	frame_size = fmt.fmt.pix.sizeimage;

	switch (io) {
		case IO_METHOD_READ:
			init_read(fmt.fmt.pix.sizeimage, dev);
			break;

		case IO_METHOD_MMAP:
			init_mmap(dev);
			break;

		case IO_METHOD_USERPTR:
			init_userp(fmt.fmt.pix.sizeimage, dev);
			break;
		case IO_METHOD_DMABUF:
			init_dmabuf(dev);
			break;
	}
}

/*
 * Set the sensor to the capture size and propagate it to the deserializer,
 * CSI-2 and ISP pads, so -W/-H crops at the sensor (when it supports that
 * size) instead of only scaling in VIN. The sensor picks the closest size it
 * supports. A pad shared by several cameras gets the largest size.
 */
#define MC_MAX_HOPS	8

struct mc_ent {
	struct media_entity_desc desc;
	struct media_pad_desc *pads;
	struct media_link_desc *links;
};

struct mc_hop {
	__u32 ent;
	int sink;	/* -1 for the sensor */
	int src;
};

struct mc_pad_size {
	__u32 ent, pad;
	unsigned int w, h;
};

static struct mc_ent *mc_ents;
static int mc_n_ents;

static void mc_free(void)
{
	for (int i = 0; i < mc_n_ents; i++) {
		free(mc_ents[i].pads);
		free(mc_ents[i].links);
	}
	free(mc_ents);
	mc_ents = NULL;
	mc_n_ents = 0;
}

static int mc_load(int mfd)
{
	struct media_entity_desc desc;

	CLEAR(desc);
	desc.id = MEDIA_ENT_ID_FLAG_NEXT;
	while (!xioctl(mfd, MEDIA_IOC_ENUM_ENTITIES, &desc)) {
		struct media_links_enum le;
		struct mc_ent *e;

		e = realloc(mc_ents, (mc_n_ents + 1) * sizeof(*e));
		if (!e)
			return -1;
		mc_ents = e;
		e = &mc_ents[mc_n_ents++];
		e->desc = desc;
		e->pads = calloc(desc.pads + 1, sizeof(*e->pads));
		e->links = calloc(desc.links + 1, sizeof(*e->links));
		if (!e->pads || !e->links)
			return -1;

		CLEAR(le);
		le.entity = desc.id;
		le.pads = e->pads;
		le.links = e->links;
		if (xioctl(mfd, MEDIA_IOC_ENUM_LINKS, &le))
			return -1;

		desc.id |= MEDIA_ENT_ID_FLAG_NEXT;
	}
	return 0;
}

static struct mc_ent *mc_find(__u32 id)
{
	for (int i = 0; i < mc_n_ents; i++)
		if (mc_ents[i].desc.id == id)
			return &mc_ents[i];
	return NULL;
}

/* The pad feeding the sink pad (ent, pad) through an enabled link */
static struct media_pad_desc *mc_upstream(__u32 ent, int pad)
{
	for (int i = 0; i < mc_n_ents; i++)
		for (int j = 0; j < mc_ents[i].desc.links; j++) {
			struct media_link_desc *l = &mc_ents[i].links[j];

			if ((l->flags & MEDIA_LNK_FL_ENABLED) &&
			    l->sink.entity == ent && l->sink.index == pad)
				return &l->source;
		}
	return NULL;
}

static int mc_open_subdev(struct mc_ent *e)
{
	char path[64], target[256], node[300];
	ssize_t n;
	char *name;

	snprintf(path, sizeof(path), "/sys/dev/char/%u:%u",
		 e->desc.dev.major, e->desc.dev.minor);
	n = readlink(path, target, sizeof(target) - 1);
	if (n < 0)
		return -1;
	target[n] = '\0';
	name = strrchr(target, '/');
	snprintf(node, sizeof(node), "/dev/%s", name ? name + 1 : target);
	return open(node, O_RDWR);
}

static int mc_count_pads(struct mc_ent *e, __u32 flag)
{
	int n = 0;

	for (int i = 0; i < e->desc.pads; i++)
		if (e->pads[i].flags & flag)
			n++;
	return n;
}

/* Sink pad of e that is routed to stream vc of its source pad src */
static int mc_routed_sink(struct mc_ent *e, int src, int vc)
{
	struct v4l2_subdev_client_capability cap = {
		.capabilities = V4L2_SUBDEV_CLIENT_CAP_STREAMS,
	};
	struct v4l2_subdev_route *routes = NULL;
	struct v4l2_subdev_routing routing;
	unsigned int len = 16;
	int sink = -1, n = 0;
	int sfd = mc_open_subdev(e);

	if (sfd >= 0 && !xioctl(sfd, VIDIOC_SUBDEV_S_CLIENT_CAP, &cap)) {
		for (;;) {
			free(routes);
			routes = calloc(len, sizeof(*routes));
			if (!routes)
				break;
			CLEAR(routing);
			routing.which = V4L2_SUBDEV_FORMAT_ACTIVE;
			routing.len_routes = len;
			routing.routes = (__u64)(uintptr_t)routes;
			if (xioctl(sfd, VIDIOC_SUBDEV_G_ROUTING, &routing))
				break;
			if (routing.num_routes <= len) {
				for (unsigned int i = 0; i < routing.num_routes; i++)
					if (routes[i].source_pad == src &&
					    routes[i].source_stream == vc &&
					    (routes[i].flags & V4L2_SUBDEV_ROUTE_FL_ACTIVE))
						sink = routes[i].sink_pad;
				break;
			}
			len = routing.num_routes;
		}
		free(routes);
	}
	if (sfd >= 0)
		close(sfd);
	if (sink >= 0)
		return sink;

	/* No routing: sink pad n carries stream n */
	for (int i = 0; i < e->desc.pads; i++)
		if ((e->pads[i].flags & MEDIA_PAD_FL_SINK) && n++ == vc)
			return i;
	return -1;
}

/* Walk from the video node up to the sensor, hops[n - 1] is the sensor */
static int mc_chain(dev_t rdev, struct mc_hop *hops)
{
	struct mc_ent *e = NULL;
	int pad = -1, vc = -1, n = 0;

	for (int i = 0; i < mc_n_ents; i++)
		if (mc_ents[i].desc.dev.major == major(rdev) &&
		    mc_ents[i].desc.dev.minor == minor(rdev))
			e = &mc_ents[i];
	if (!e)
		return -1;
	for (int i = 0; i < e->desc.pads; i++)
		if (e->pads[i].flags & MEDIA_PAD_FL_SINK)
			pad = i;

	while (pad >= 0 && n < MC_MAX_HOPS) {
		struct media_pad_desc *src = mc_upstream(e->desc.id, pad);
		int sinks;

		if (!src || !(e = mc_find(src->entity)))
			return -1;

		/* The first multi-output entity (the ISP) selects the VC */
		if (vc < 0 && mc_count_pads(e, MEDIA_PAD_FL_SOURCE) > 1) {
			vc = 0;
			for (int i = 0; i < src->index; i++)
				if (e->pads[i].flags & MEDIA_PAD_FL_SOURCE)
					vc++;
		}

		sinks = mc_count_pads(e, MEDIA_PAD_FL_SINK);
		if (!sinks) {
			pad = -1;
		} else if (sinks == 1) {
			for (int i = 0; i < e->desc.pads; i++)
				if (e->pads[i].flags & MEDIA_PAD_FL_SINK)
					pad = i;
		} else {
			pad = mc_routed_sink(e, src->index, vc < 0 ? 0 : vc);
			if (pad < 0)
				return -1;
		}

		hops[n].ent = e->desc.id;
		hops[n].sink = pad;
		hops[n].src = src->index;
		n++;
		if (pad < 0)
			return n;
	}
	return -1;
}

static int mc_set_size(__u32 ent, int pad, unsigned int *w, unsigned int *h)
{
	struct v4l2_subdev_format f;
	int ret = -1;
	int sfd = mc_open_subdev(mc_find(ent));

	if (sfd < 0)
		return -1;
	CLEAR(f);
	f.which = V4L2_SUBDEV_FORMAT_ACTIVE;
	f.pad = pad;
	if (!xioctl(sfd, VIDIOC_SUBDEV_G_FMT, &f)) {
		f.format.width = *w;
		f.format.height = *h;
		if (!xioctl(sfd, VIDIOC_SUBDEV_S_FMT, &f)) {
			*w = f.format.width;
			*h = f.format.height;
			ret = 0;
		}
	}
	close(sfd);
	return ret;
}

static void mc_add_size(struct mc_pad_size *t, int *n, __u32 ent, __u32 pad,
			unsigned int w, unsigned int h)
{
	int i;

	for (i = 0; i < *n; i++)
		if (t[i].ent == ent && t[i].pad == pad)
			break;
	if (i == *n) {
		t[i] = (struct mc_pad_size){ ent, pad, w, h };
		(*n)++;
	}
	if (w > t[i].w)
		t[i].w = w;
	if (h > t[i].h)
		t[i].h = h;
}

static void setup_source_size(int first, int count)
{
	struct mc_hop hops[N_DEVS_MAX][MC_MAX_HOPS];
	struct mc_pad_size sizes[N_DEVS_MAX * MC_MAX_HOPS * 2];
	int n_hops[N_DEVS_MAX] = {0};
	int n_sizes = 0, mfd = -1;
	char name[32];
	struct stat st;

	if (stat(dev_name[first], &st))
		return;

	for (int m = 0; m < 16 && mfd < 0; m++) {
		snprintf(name, sizeof(name), "/dev/media%d", m);
		mfd = open(name, O_RDWR);
		if (mfd < 0)
			continue;
		if (mc_load(mfd) || mc_chain(st.st_rdev, hops[first]) < 0) {
			mc_free();
			close(mfd);
			mfd = -1;
		}
	}
	if (mfd < 0) {
		fprintf(stderr, "%s: no media graph, keep the media-ctl format\n",
			dev_name[first]);
		return;
	}

	for (int dev = first; dev < first + count; dev++) {
		struct mc_hop *sensor;
		unsigned int w = WIDTH, h = HEIGHT;

		if (stat(dev_name[dev], &st))
			continue;
		n_hops[dev] = mc_chain(st.st_rdev, hops[dev]);
		if (n_hops[dev] <= 0) {
			n_hops[dev] = 0;
			continue;
		}

		sensor = &hops[dev][n_hops[dev] - 1];
		if (mc_set_size(sensor->ent, sensor->src, &w, &h)) {
			fprintf(stderr, "%s: cannot set %s to %ux%u\n", dev_name[dev],
				mc_find(sensor->ent)->desc.name, w, h);
			n_hops[dev] = 0;
			continue;
		}

		for (int i = n_hops[dev] - 2; i >= 0; i--) {
			struct mc_hop *hop = &hops[dev][i];

			mc_add_size(sizes, &n_sizes, hop->ent, hop->sink, w, h);
			/* Per-camera sink pads, the source pad is shared */
			if (mc_count_pads(mc_find(hop->ent), MEDIA_PAD_FL_SINK) > 1)
				mc_add_size(sizes, &n_sizes, hop->ent, hop->src, w, h);
		}
	}

	for (int i = 0; i < n_sizes; i++) {
		unsigned int w = sizes[i].w, h = sizes[i].h;

		if (mc_set_size(sizes[i].ent, sizes[i].pad, &w, &h))
			fprintf(stderr, "cannot set %s:%u to %ux%u\n",
				mc_find(sizes[i].ent)->desc.name, sizes[i].pad,
				sizes[i].w, sizes[i].h);
	}

	mc_free();
	close(mfd);
}

static void close_device(int dev)
{
	if (-1 == close(fd[dev]))
		errno_exit("close");

	fd[dev] = -1;
}

static void open_device(int dev)
{
	struct stat st;

	if (-1 == stat(dev_name[dev], &st)) {
		fprintf(stderr, "Cannot identify '%s': %d, %s\n",
			 dev_name[dev], errno, strerror(errno));
		exit(EXIT_FAILURE);
	}

	if (!S_ISCHR(st.st_mode)) {
		fprintf(stderr, "%s is no device\n", dev_name[dev]);
		exit(EXIT_FAILURE);
	}

	fd[dev] = open(dev_name[dev], O_RDWR /* required */ | O_NONBLOCK, 0);

	if (-1 == fd[dev]) {
		fprintf(stderr, "Cannot open '%s': %d, %s\n",
			 dev_name[dev], errno, strerror(errno));
		exit(EXIT_FAILURE);
	}
}

/* /dev/fb0 is only used by the legacy uyvy path; raw/rgb32 draw into the
 * DRM dumb buffer instead. */
static int use_fbdev(void)
{
	return out_fb && !strcmp(output.name, "uyvy");
}

static void open_fb(void)
{
	if (use_fbdev()) {
		fbfd = open(fbdev_name, O_RDWR, 0);
		if (-1 == fbfd) {
			fprintf(stderr, "Cannot open '%s': %d, %s\n",
				 fbdev_name, errno, strerror(errno));
			exit(EXIT_FAILURE);
		}

		// Get fixed screen information
		if (ioctl(fbfd, FBIOGET_FSCREENINFO, &finfo) == -1) {
			perror("Error reading fixed information");
			exit(EXIT_FAILURE);
		}
		// Get variable screen information
		if (ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) == -1) {
			perror("Error reading variable information");
			exit(EXIT_FAILURE);
		}
//		  printf("%dx%d, %dbpp\n", vinfo.xres, vinfo.yres, vinfo.bits_per_pixel);

		printf("%s Fixed Info:\n"
				"	%s	@ 0x%lx, len=%d, line=%d bytes,\n",
			fbdev_name, finfo.id,
			finfo.smem_start,
			finfo.smem_len,
			finfo.line_length);

		printf("   Geometry - %u x %u (virtual %u x %u), %u bpp%s\n",
			vinfo.xres,
			vinfo.yres,
			vinfo.xres_virtual,
			vinfo.yres_virtual,
			vinfo.bits_per_pixel,
			vinfo.grayscale ? ", greyscale" : "");


		// Figure out the size of the screen in bytes
		screensize = finfo.smem_len; //vinfo.xres * vinfo.yres * vinfo.bits_per_pixel / 8;

		// Map the device to memory
		fbmem = (char *)mmap(0, screensize, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
		if (fbmem == MAP_FAILED) {
			perror("Error: failed to map framebuffer device to memory");
			exit(EXIT_FAILURE);
		}
	}
}

static void close_fb(void)
{
	if (use_fbdev()) {
		munmap(fbmem, screensize);
		close(fbfd);
		fbfd = -1;
	}
}

static int modeset_create_fb(int fd, struct modeset_dev *dev)
{
	struct drm_mode_create_dumb creq;
	struct drm_mode_destroy_dumb dreq;
	struct drm_mode_map_dumb mreq;
	int ret;

	/* create dumb buffer */
	memset(&creq, 0, sizeof(creq));
	creq.width = dev->width;
	creq.height = dev->height;
	creq.bpp = 32;
	ret = drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq);
	if (ret < 0) {
		fprintf(stderr, "cannot create dumb buffer (%d): %m\n",
			errno);
		return -errno;
	}
	dev->stride = creq.pitch;
	dev->size = creq.size;
	dev->handle = creq.handle;

	/* create framebuffer object for the dumb-buffer */
	{
	uint32_t fourcc = DRM_FORMAT_XRGB8888;
	uint32_t offsets[4] = { 0 };
	uint32_t pitches[4] = {dev->stride};
	uint32_t bo_handles[4] = {dev->handle};
	ret = drmModeAddFB2(fd, dev->width, dev->height, fourcc,
		bo_handles, pitches, offsets, &dev->fb, 0);
	}
	if (ret) {
		fprintf(stderr, "cannot create framebuffer (%d): %m\n",
			errno);
		ret = -errno;
		goto err_destroy;
	}

	/* prepare buffer for memory mapping */
	memset(&mreq, 0, sizeof(mreq));
	mreq.handle = dev->handle;
	ret = drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq);
	if (ret) {
		fprintf(stderr, "cannot map dumb buffer (%d): %m\n",
			errno);
		ret = -errno;
		goto err_fb;
	}

	/* perform actual memory mapping */
	dev->map = mmap(0, dev->size, PROT_READ | PROT_WRITE, MAP_SHARED,
		fd, mreq.offset);
	if (dev->map == MAP_FAILED) {
		fprintf(stderr, "cannot mmap dumb buffer (%d): %m\n",
			errno);
		ret = -errno;
		goto err_fb;
	}

	/* clear the framebuffer to 0 */
	memset(dev->map, 100, dev->size);

	return 0;

err_fb:
	drmModeRmFB(fd, dev->fb);
err_destroy:
	memset(&dreq, 0, sizeof(dreq));
	dreq.handle = dev->handle;
	drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
	return ret;
}

static int modeset_find_crtc(int fd, drmModeRes *res, drmModeConnector *conn,
		 struct modeset_dev *dev)
{
	drmModeEncoder *enc;
	unsigned int i, j;
	int32_t crtc;
	struct modeset_dev *iter;

	/* first try the currently conected encoder+crtc */
	if (conn->encoder_id)
		enc = drmModeGetEncoder(fd, conn->encoder_id);
	else
		enc = NULL;

	if (enc) {
		if (enc->crtc_id) {
			crtc = enc->crtc_id;
			for (iter = modeset_list; iter; iter = iter->next) {
				if (iter->crtc == crtc) {
					crtc = -1;
					break;
				}
			}

			if (crtc >= 0) {
				drmModeFreeEncoder(enc);
				dev->crtc = crtc;
				return 0;
			}
		}

		drmModeFreeEncoder(enc);
	}

	/* If the connector is not currently bound to an encoder or if the
	 * encoder+crtc is already used by another connector (actually unlikely
	 * but lets be safe), iterate all other available encoders to find a
	 * matching CRTC. */
	for (i = 0; i < conn->count_encoders; ++i) {
		enc = drmModeGetEncoder(fd, conn->encoders[i]);
		if (!enc) {
			fprintf(stderr, "cannot retrieve encoder %u:%u (%d): %m\n",
			i, conn->encoders[i], errno);
			continue;
		}

		/* iterate all global CRTCs */
		for (j = 0; j < res->count_crtcs; ++j) {
			/* check whether this CRTC works with the encoder */
			if (!(enc->possible_crtcs & (1 << j)))
				continue;

			/* check that no other device already uses this CRTC */
			crtc = res->crtcs[j];
			for (iter = modeset_list; iter; iter = iter->next) {
				if (iter->crtc == crtc) {
					crtc = -1;
					break;
				}
			}

			/* we have found a CRTC, so save it and return */
			if (crtc >= 0) {
				drmModeFreeEncoder(enc);
				dev->crtc = crtc;
				return 0;
			}
		}

		drmModeFreeEncoder(enc);
	}

	fprintf(stderr, "cannot find suitable CRTC for connector %u\n",
	conn->connector_id);
	return -ENOENT;
}

static int modeset_setup_dev(int fd, drmModeRes *res, drmModeConnector *conn,
		 struct modeset_dev *dev)
{
	int ret;

	/* check if a monitor is connected */
	if (conn->connection != DRM_MODE_CONNECTED) {
		fprintf(stderr, "ignoring unused connector %u\n",
			conn->connector_id);
		return -ENOENT;
	}

	/* check if there is at least one valid mode */
	if (conn->count_modes == 0) {
		fprintf(stderr, "no valid mode for connector %u\n",
			conn->connector_id);
		return -EFAULT;
	}

	/* copy the mode information into our device structure */
	memcpy(&dev->mode, &conn->modes[0], sizeof(dev->mode));
	dev->width = conn->modes[0].hdisplay;
	dev->height = conn->modes[0].vdisplay;
	fprintf(stderr, "mode for connector %u is %ux%u\n",
	conn->connector_id, dev->width, dev->height);

	/* find a crtc for this connector */
	ret = modeset_find_crtc(fd, res, conn, dev);
	if (ret) {
		fprintf(stderr, "no valid crtc for connector %u\n",
			conn->connector_id);
		return ret;
	}

	/* create a framebuffer for this CRTC */
	ret = modeset_create_fb(fd, dev);
	if (ret) {
		fprintf(stderr, "cannot create framebuffer for connector %u\n",
			conn->connector_id);
		return ret;
	}

	return 0;
}

/* Frames are drawn into modeset_list (head), so move the connector with the
 * largest mode there instead of relying on connector enumeration order. */
static void modeset_select_largest(void)
{
	struct modeset_dev *best = modeset_list, *prev = NULL, *iter, *iter_prev;

	for (iter_prev = NULL, iter = modeset_list; iter; iter_prev = iter, iter = iter->next) {
		if ((unsigned long)iter->width * iter->height >
		    (unsigned long)best->width * best->height) {
			best = iter;
			prev = iter_prev;
		}
	}

	if (best && prev) {
		prev->next = best->next;
		best->next = modeset_list;
		modeset_list = best;
	}
}

static int modeset_prepare(int fd)
{
	drmModeRes *res;
	drmModeConnector *conn;
	int i, ret;
	struct modeset_dev *dev;

	/* retrieve resources */
	res = drmModeGetResources(fd);
	if (!res) {
		fprintf(stderr, "cannot retrieve DRM resources (%d): %m\n",
			errno);
		return -errno;
	}

	/* iterate all connectors */
	for (i = res->count_connectors - 1; i >= 0; i--) {
		/* get information for each connector */
		conn = drmModeGetConnector(fd, res->connectors[i]);
		if (!conn) {
			fprintf(stderr, "cannot retrieve DRM connector %u:%u (%d): %m\n",
			i, res->connectors[i], errno);
			continue;
		}

		/* skip if not connected */
		if (conn->connection != DRM_MODE_CONNECTED) {
			fprintf(stderr, "connector %u NOT connected, skip\n", conn->connector_id);
			drmModeFreeConnector(conn);
			continue;
		}

		/* skip if no valid mode */
		if (conn->count_modes <= 0) {
			fprintf(stderr, "connector %u has NO valid modes, skip\n", conn->connector_id);
			drmModeFreeConnector(conn);
			continue;
		}

		/* create a device structure */
		dev = malloc(sizeof(*dev));
		memset(dev, 0, sizeof(*dev));
		dev->conn = conn->connector_id;

		/* call helper function to prepare this connector */
		ret = modeset_setup_dev(fd, res, conn, dev);
		if (ret) {
			if (ret != -ENOENT) {
				errno = -ret;
				fprintf(stderr, "cannot setup device for connector %u:%u (%d): %m\n",
					i, res->connectors[i], errno);
			}
			free(dev);
			drmModeFreeConnector(conn);
			continue;
		}

		/* free connector data and link device into global list */
		drmModeFreeConnector(conn);
		dev->next = modeset_list;
		modeset_list = dev;
	}

	/* free resources again */
	drmModeFreeResources(res);
	return 0;
}

static void modeset_cleanup(int fd)
{
	struct modeset_dev *iter;
	struct drm_mode_destroy_dumb dreq;

	while (modeset_list) {
		/* remove from global list */
		iter = modeset_list;
		modeset_list = iter->next;

		/* restore saved CRTC configuration */
		drmModeSetCrtc(fd,
			   iter->saved_crtc->crtc_id,
			   iter->saved_crtc->buffer_id,
			   iter->saved_crtc->x,
			   iter->saved_crtc->y,
			   &iter->conn,
			   1,
			   &iter->saved_crtc->mode);
		drmModeFreeCrtc(iter->saved_crtc);

		/* unmap buffer */
		munmap(iter->map, iter->size);

		/* delete framebuffer */
		drmModeRmFB(fd, iter->fb);

		/* delete dumb buffer */
		memset(&dreq, 0, sizeof(dreq));
		dreq.handle = iter->handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);

		/* free allocated memory */
		free(iter);
	}
}

static void usage(FILE *fp, char **argv)
{
	fprintf(fp,
		 "Usage: %s [options]\n\n"
		 "Version 1.3\n"
		 "Options:\n"
		 "-d | --device name   Video device name [%s]\n"
		 "-D | --ndev	   Number of devices to capture simultaneously [%d]\n"
		 "-h | --help	   Print this message\n"
		 "-m | --mmap	   Use memory mapped buffers [default]\n"
		 "-r | --read	   Use read() calls\n"
		 "-u | --userp	   Use application allocated buffers\n"
		 "-a | --dmabuf	   Use dmabuf allocated buffers\n"
		 "-o | --output	   Outputs stream to stdout\n"
		 "-F | --output_fb	   Outputs stream to framebuffer: rcar-du, rcar-vcon [%s]\n"
		 "-f | --format	   Set pixel format: raw8, raw10, raw12, raw14, raw16, raw20, raw24, raw28, uyvy, yuyv, rgb565, rgb32, nv12, nv16, grey [%s]\n"
		 "-c | --count	   Number of frames to grab [%i]\n"
		 "-z | --fps_count	   Enable fps show\n"
		 "-s | --framerate	   Set framerate\n"
		 "-L | --left	   Video left crop [%i]\n"
		 "-T | --top	   Video top crop [%i]\n"
		 "-W | --width	   Video width, also sets the sensor size [%i]\n"
		 "-H | --height	   Video height, also sets the sensor size [%i]\n"
		 "-t | --timeout	   Select timeout [%i]sec\n"
		 "",
		 argv[0], dev_name[0], n_devs, drmdev_name, format_name, frame_count, LEFT, TOP, WIDTH, HEIGHT, timeout);
}

static const char short_options[] = "d:D:hmrauoF:f:c:zs:L:T:W:H:t:";

static const struct option
long_options[] = {
	{ "device", required_argument, NULL, 'd' },
	{ "ndev",	required_argument, NULL, 'D' },
	{ "help",	no_argument,	   NULL, 'h' },
	{ "mmap",	no_argument,	   NULL, 'm' },
	{ "read",	no_argument,	   NULL, 'r' },
	{ "userp",	no_argument,	   NULL, 'u' },
	{ "dmabuf",	no_argument,	   NULL, 'a' },
	{ "output", no_argument,	   NULL, 'o' },
	{ "output_fb", required_argument,	   NULL, 'F' },
	{ "format", required_argument, NULL, 'f' },
	{ "count",	required_argument, NULL, 'c' },
	{ "fps_count",	required_argument, NULL, 'z' },
	{ "framerate",	required_argument, NULL, 's' },
	{ "left",  required_argument, NULL, 'L' },
	{ "top",  required_argument, NULL, 'T' },
	{ "width",	required_argument, NULL, 'W' },
	{ "height",	 required_argument, NULL, 'H' },
	{ "timeout",  required_argument, NULL, 't' },
	{ 0, 0, 0, 0 }
};

int extractNumber(const char* str) {
	const char* ptr = str;
	while (*ptr) {
		if (*ptr >= '0' && *ptr <= '9') {
			return atoi(ptr);
		}
		ptr++;
	}
	return -1;	// Return -1 if no number is found
}

int main(int argc, char **argv)
{
	int dev, n_active = 0;
	dev_name[0] = "/dev/video0";
	fbdev_name = "/dev/fb0";
	format_name = "uyvy";
	drmdev_name = "rcar-du";
	int ret, fd = 0;
	struct modeset_dev *iter;
	struct stat st;

	for (;;) {
		int idx;
		int c;

		c = getopt_long(argc, argv,
				short_options, long_options, &idx);

		if (-1 == c)
			break;

		switch (c) {
		case 0: /* getopt_long() flag */
			break;

		case 'd':
			dev_name[0] = optarg;
			start_dev = extractNumber(optarg);
			break;

		case 'D':
			errno = 0;
			n_devs = strtol(optarg, NULL, 0);
			if (errno)
				errno_exit(optarg);
			break;

		case 'h':
			usage(stdout, argv);
			exit(EXIT_SUCCESS);

		case 'm':
			io = IO_METHOD_MMAP;
			break;

		case 'a':
			io = IO_METHOD_DMABUF;
			break;

		case 'r':
			io = IO_METHOD_READ;
			break;

		case 'u':
			io = IO_METHOD_USERPTR;
			break;

		case 'o':
			out_buf++;
			break;

		case 'F':
			out_fb++;
			drmdev_name = optarg;
			break;

		case 'f':
			format_name = optarg;
			break;

		case 'c':
			errno = 0;
			frame_count = strtol(optarg, NULL, 0);
			if (errno)
				errno_exit(optarg);
			break;

		case 'z':
			fps_count = 1;
			break;

		case 's':
			errno = 0;
			framerate = strtol(optarg, NULL, 0);
			if (errno)
				errno_exit(optarg);
			break;

		case 'L':
			errno = 0;
			LEFT = strtol(optarg, NULL, 0);
			if (errno)
				errno_exit(optarg);
			break;

		case 'T':
			errno = 0;
			TOP = strtol(optarg, NULL, 0);
			if (errno)
				errno_exit(optarg);
			break;

		case 'W':
			errno = 0;
			WIDTH = strtol(optarg, NULL, 0);
			if (errno)
				errno_exit(optarg);
			break;

		case 'H':
			errno = 0;
			HEIGHT = strtol(optarg, NULL, 0);
			if (errno)
				errno_exit(optarg);
			break;

		case 't':
			errno = 0;
			timeout = strtol(optarg, NULL, 0);
			if (errno)
				errno_exit(optarg);
			break;

		default:
			usage(stderr, argv);
			exit(EXIT_FAILURE);
		}
	}

	/* Temporarily, writing to ppm function only support 1 device */
	n_devs = out_buf ? 1 : n_devs;

	if (io == IO_METHOD_USERPTR) {
		if (n_devs > 8) {
			fprintf(stderr, "Temporarily, IO_METHOD_USERPTR mode only supports up to 8 cameras to capture simultaneously\n");
			return 0;
		}
		/* cmem initialization */
		if (-1 == stat(cmem_name[N_BUFFERS_MAX-1], &st)) {
			fprintf(stderr, "Initialize cmem for IO_METHOD_USERPTR allocation\n");
			cmem_init();
		}
		cmem = 0;
	}

	setup_source_size(start_dev, n_devs);

	/*
	 * Init Video Capture, a camera that fails to start is skipped. Close it
	 * only after the others started: the deserializer keeps its links up
	 * while a video node is open.
	 */
	int skipped[N_DEVS_MAX] = {0};

	for (dev = start_dev; dev < start_dev+n_devs; dev++) {
		open_device(dev);
		init_device(dev);
		if (start_capturing(dev)) {
			uninit_device(dev);
			skipped[dev] = 1;
			continue;
		}
		n_active++;
	}
	for (dev = start_dev; dev < start_dev+n_devs; dev++)
		if (skipped[dev])
			close_device(dev);

	if (!n_active) {
		fprintf(stderr, "No camera started\n");
		exit(EXIT_FAILURE);
	}

	if (out_fb) {
		/* Open DRM device */
		fd = drmOpen(drmdev_name, NULL);
		if (fd < 0) {
			fprintf(stderr, "Cannot open '%s': %d, %s\n",
				drmdev_name, errno, strerror(errno));
			return 0;
		}

		/* prepare all connectors and CRTCs */
		ret = modeset_prepare(fd);
		if (ret)
			goto out_close;
		modeset_select_largest();

		/* perform actual modesetting on each found connector+CRTC */
		for (iter = modeset_list; iter; iter = iter->next) {
			iter->saved_crtc = drmModeGetCrtc(fd, iter->crtc);
			ret = drmModeSetCrtc(fd, iter->crtc, iter->fb, 0, 0,
				&iter->conn, 1, &iter->mode);
			if (ret)
				fprintf(stderr, "cannot set CRTC for connector %u (%d): %m\n",
					iter->conn, errno);
		}

		if (modeset_list)
			printf("DRM display: connector %u, %u x %u, stride %u bytes (%s)\n",
				modeset_list->conn, modeset_list->width, modeset_list->height,
				modeset_list->stride, drmdev_name);
	}

	open_fb();
	mainloop(start_dev);
	close_fb();

	for (dev = start_dev; dev < start_dev+n_devs; dev++) {
		if (skipped[dev])
			continue;
		stop_capturing(dev);
		uninit_device(dev);
		close_device(dev);
	}

out_close:
	if (out_fb)
		modeset_cleanup(fd);
	return 0;
}
