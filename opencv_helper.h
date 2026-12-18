#ifndef OPENCV_HELPER_H
#define OPENCV_HELPER_H

#ifdef __cplusplus
extern "C" {
#endif

enum bayer_pattern {
	BAYER_RGGB,
	BAYER_GREY,	/* monochrome, no demosaic */
};

void convert_bayer_to_rgb(char* bayer,
                          int width, int height,
                          int bpp, int pattern,
                          char *output, int out_stride);

#ifdef __cplusplus
}
#endif

#endif /* OPENCV_HELPER_H */
