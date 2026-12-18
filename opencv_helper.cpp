#include <opencv2/opencv.hpp>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "opencv_helper.h"

using namespace cv;


/* Optional per-stage profiling, enabled with CAPTURE_PROFILE=1. Reports wall
 * time and process CPU time per frame: cpu/wall ~ number of busy cores. */
struct stage_prof {
	const char *name;
	double wall, cpu;
};

static double now_ns(clockid_t id) {
	struct timespec ts;
	clock_gettime(id, &ts);
	return ts.tv_sec * 1e9 + ts.tv_nsec;
}

struct stage_timer {
	stage_prof &p;
	double w0, c0;
	bool on;
	stage_timer(stage_prof &s, bool enable) : p(s), on(enable) {
		if (on) { w0 = now_ns(CLOCK_MONOTONIC); c0 = now_ns(CLOCK_PROCESS_CPUTIME_ID); }
	}
	~stage_timer() {
		if (on) {
			p.wall += now_ns(CLOCK_MONOTONIC) - w0;
			p.cpu += now_ns(CLOCK_PROCESS_CPUTIME_ID) - c0;
		}
	}
};

/* Reduce a bpp-bit Bayer plane to 8 bit: (v & mask) >> (bpp - 8) */
template <typename T>
static void reduce_to_8bit(const cv::Mat& src, cv::Mat& dst, T mask, int shift) {
	cv::parallel_for_(cv::Range(0, src.rows), [&](const cv::Range& r) {
		for (int y = r.start; y < r.end; y++) {
			const T* s = src.ptr<T>(y);
			uint8_t* d = dst.ptr<uint8_t>(y);
			for (int x = 0; x < src.cols; x++)
				d[x] = (uint8_t)((s[x] & mask) >> shift);
		}
	});
}

extern "C" {


/* Convert one Bayer/grey frame into BGRA written straight to `output`, which
 * may have a line stride (e.g. a DRM dumb buffer) larger than width * 4. */
void convert_bayer_to_rgb(char* bayer,
                          int width, int height,
                          int bpp, int pattern,
                          char* output, int out_stride) {
	/* Scratch planes are reused across calls to avoid per-frame allocation */
	static cv::Mat bayer8, bgr;
	int type_code;

	switch (bpp) {
	case 8:
		type_code = CV_8UC1;
		break;
	case 10:
	case 12:
	case 14:
	case 16:
		type_code = CV_16UC1; // 16-bit align
		break;
	case 20:
	case 24:
	case 28:
		type_code = CV_32SC1; // 32-bit align
		break;
	default:
		fprintf(stderr, "Unsupported bit-depth %d\n", bpp);
		return;
	}

	static const bool profile = getenv("CAPTURE_PROFILE") != NULL;
	static bool threads_set;

	if (!threads_set) {
		/* A single thread already sustains 30fps at 4K. More threads only
		 * spin-wait (CPU load) and compete with the display for DDR bandwidth. */
		cv::setNumThreads(1);
		threads_set = true;
	}

	static stage_prof p_reduce = {"reduce8"}, p_demosaic = {"demosaic"};
	static int frames;

	cv::Mat src(height, width, type_code, bayer);
	cv::Mat in8;

	if (bpp == 8) {
		in8 = src;
	} else {
		stage_timer t(p_reduce, profile);
		uint32_t mask = (uint32_t)((1ULL << bpp) - 1);

		bayer8.create(height, width, CV_8UC1);
		if (type_code == CV_16UC1)
			reduce_to_8bit<uint16_t>(src, bayer8, (uint16_t)mask, bpp - 8);
		else
			reduce_to_8bit<uint32_t>(src, bayer8, mask, bpp - 8);
		in8 = bayer8;
	}

	cv::Mat dst(height, width, CV_8UC4, output, out_stride);

	{
		stage_timer t(p_demosaic, profile);

		if (pattern == BAYER_GREY) {
			cv::cvtColor(in8, dst, cv::COLOR_GRAY2BGRA);
		} else {
			/* Demosaic straight to 4 channels (alpha = 255) in the output,
			 * skipping the BGR scratch plane and a second full-frame pass. */
			static bool direct_bgra = true;

			if (direct_bgra) {
				try {
					cv::cvtColor(in8, dst, cv::COLOR_BayerRGGB2BGR, 4);
				} catch (const cv::Exception &) {
					direct_bgra = false;
				}
			}
			if (!direct_bgra) {
				cv::cvtColor(in8, bgr, cv::COLOR_BayerRGGB2BGR);
				cv::cvtColor(bgr, dst, cv::COLOR_BGR2BGRA);
			}
		}
	}

	if (profile && ++frames == 60) {
		stage_prof *ps[] = {&p_reduce, &p_demosaic};
		for (stage_prof *p : ps) {
			fprintf(stderr, "[prof] %-9s wall %6.2f ms  cpu %6.2f ms /frame (~%.1f cores)\n",
				p->name, p->wall / frames / 1e6, p->cpu / frames / 1e6,
				p->wall > 0 ? p->cpu / p->wall : 0.0);
			p->wall = p->cpu = 0;
		}
		frames = 0;
	}
}

} // extern "C"
