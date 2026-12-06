#ifndef NN_SCALE_H
#define NN_SCALE_H

#include <stdint.h>

/*
 * Nearest-neighbour scaler with YUV420P -> 32bpp conversion (BT.601,
 * limited range, the same as libswscale's default).  Each source row is
 * converted once into a line buffer and then expanded to the destination
 * rows that use it, so an upscale costs little more than a 1:1 conversion.
 * The destination is only written, never read (the framebuffer may be
 * uncached).
 */
typedef struct NNScaler NNScaler;

/*
 * roff/goff/boff: byte position (0..3) of each colour in a destination
 * pixel in memory; the fourth byte is set to 0.  nthreads: number of
 * threads (0 = one per CPU).  Returns NULL if memory is exhausted.
 */
NNScaler *nn_create(int sw, int sh, int dw, int dh,
		    int roff, int goff, int boff, int nthreads);

/* data/linesize: the three planes of a YUV420P frame of size sw x sh */
void nn_scale(NNScaler *s, const uint8_t *const data[3], const int linesize[3],
	      uint8_t *dst, int dst_stride);

void nn_free(NNScaler *s);

#endif
