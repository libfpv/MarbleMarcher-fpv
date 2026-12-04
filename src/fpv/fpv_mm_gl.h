#pragma once
// The drone's OpenGL drawing (fpv_mm_gl.cpp): libfpv's video feed renderer for the goggles, its
// overlay and OSD renderer, and a static of our own for a lost feed with the noise effect off.
#ifdef FPV_DRONE

#include <libfpv.h>

namespace fpv_mm_gl {

// With the window's GL context current. Again after the window (and its context) is recreated.
bool Init();
// The goggles over the whole window: the scene (scene_tex, top row first, as the game's compute
// shaders write it) through libfpv's video feed (the lens, and the feed's effects), the OSD too.
void Goggles(const fpv_frame &frame, unsigned int scene_tex, int scene_w, int scene_h, int fb_w, int fb_h);
// A lost feed's static over the whole window (the video feed's noise is off), at time t (s).
void Static(int fb_w, int fb_h, float t);
// libfpv draw data (the overlay)
void Draw(const fpv_draw_data *dd, int fb_w, int fb_h);
// self test: the window's picture as a BMP
void SaveBmp(const char *path, int fb_w, int fb_h);

} // namespace fpv_mm_gl

#endif
