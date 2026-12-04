// The drone's OpenGL drawing: see fpv_mm_gl.h.
#ifdef FPV_DRONE

#include <GL/glew.h>
#include <cstdio>
#include <cstring>
#include <vector>

#define FPV_RENDER_GL3_IMPLEMENTATION
#include "fpv_render_gl3.h"
#define FPV_VIDEO_GL3_IMPLEMENTATION
#include "fpv_video_gl3.h"

#include "fpv_mm_gl.h"

namespace fpv_mm_gl {

static fpv_gl3 sUi;
static fpv_video_gl3 sVideo;
static bool sReady;
// the scene turned the right way up for the video feed (GL's bottom row first)
static GLuint sFlipFbo[2], sFlipTex;
static int sFlipW, sFlipH;
static GLuint sStaticProg, sStaticVao;
static GLint sStaticTime;

static const char *kStaticVs =
	"#version 330 core\n"
	"void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
	"  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
// grey snow, streaked along the lines and rolling, as a receiver shows with no transmitter
static const char *kStaticFs =
	"#version 330 core\n"
	"uniform float t;\n"
	"out vec4 col;\n"
	"float h(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }\n"
	"void main() {\n"
	"  vec2 p = gl_FragCoord.xy;\n"
	"  float line = floor(p.y / 2.0);\n"
	"  float f = floor(t * 60.0);\n"
	"  float n = h(vec2(floor(p.x / 2.0) + h(vec2(line, f)) * 97.0, line + f * 13.0));\n"
	"  float streak = h(vec2(line, f * 0.37)) * 0.25;\n"
	"  float v = clamp(n * 0.8 + streak - 0.1, 0.0, 1.0);\n"
	"  col = vec4(vec3(v * 0.85), 1.0);\n"
	"}\n";

static GLuint Compile(GLenum type, const char *src) {
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, nullptr);
	glCompileShader(s);
	GLint ok = 0;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024];
		glGetShaderInfoLog(s, sizeof(log), nullptr, log);
		fprintf(stderr, "fpv: static shader: %s\n", log);
	}
	return s;
}

bool Init() {
	memset(&sUi, 0, sizeof(sUi));
	memset(&sVideo, 0, sizeof(sVideo));
	sFlipFbo[0] = sFlipFbo[1] = sFlipTex = 0;
	sFlipW = sFlipH = 0;
	sReady = fpv_gl3_init(&sUi) != 0;
	if (!fpv_video_gl3_init(&sVideo)) {
		fprintf(stderr, "fpv: the video feed renderer failed to start\n");
		sReady = false;
	}
	GLuint vs = Compile(GL_VERTEX_SHADER, kStaticVs), fs = Compile(GL_FRAGMENT_SHADER, kStaticFs);
	sStaticProg = glCreateProgram();
	glAttachShader(sStaticProg, vs);
	glAttachShader(sStaticProg, fs);
	glLinkProgram(sStaticProg);
	glDeleteShader(vs);
	glDeleteShader(fs);
	sStaticTime = glGetUniformLocation(sStaticProg, "t");
	glGenVertexArrays(1, &sStaticVao);
	return sReady;
}

// copies the scene upside down into sFlipTex
static void Flip(unsigned int scene_tex, int w, int h) {
	// the game's compute shaders wrote it as an image
	glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
	GLint lastRead = 0, lastDraw = 0, lastTex = 0;
	glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &lastRead);
	glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &lastDraw);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &lastTex);
	if (!sFlipFbo[0]) glGenFramebuffers(2, sFlipFbo);
	if (!sFlipTex || sFlipW != w || sFlipH != h) {
		if (!sFlipTex) glGenTextures(1, &sFlipTex);
		glBindTexture(GL_TEXTURE_2D, sFlipTex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sFlipFbo[1]);
		glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sFlipTex, 0);
		sFlipW = w;
		sFlipH = h;
	}
	glBindFramebuffer(GL_READ_FRAMEBUFFER, sFlipFbo[0]);
	glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scene_tex, 0);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sFlipFbo[1]);
	GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
	glDisable(GL_SCISSOR_TEST);
	glBlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	if (scissor) glEnable(GL_SCISSOR_TEST);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, lastRead);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, lastDraw);
	glBindTexture(GL_TEXTURE_2D, lastTex);
}

void Goggles(const fpv_frame &frame, unsigned int scene_tex, int scene_w, int scene_h, int fb_w, int fb_h) {
	if (!sReady) return;
	Flip(scene_tex, scene_w, scene_h);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	fpv_video_gl3_draw(&sVideo, &sUi, &frame, sFlipTex, scene_w, scene_h, fb_w, fb_h, 1);
}

void Static(int fb_w, int fb_h, float t) {
	if (!sStaticProg) return;
	GLint lastProg = 0, lastVao = 0, vp[4];
	glGetIntegerv(GL_CURRENT_PROGRAM, &lastProg);
	glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &lastVao);
	glGetIntegerv(GL_VIEWPORT, vp);
	GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), scissor = glIsEnabled(GL_SCISSOR_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_SCISSOR_TEST);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, fb_w, fb_h);
	glUseProgram(sStaticProg);
	glUniform1f(sStaticTime, t);
	glBindVertexArray(sStaticVao);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glBindVertexArray(lastVao);
	glUseProgram(lastProg);
	glViewport(vp[0], vp[1], vp[2], vp[3]);
	if (blend) glEnable(GL_BLEND);
	if (depth) glEnable(GL_DEPTH_TEST);
	if (scissor) glEnable(GL_SCISSOR_TEST);
}

void Draw(const fpv_draw_data *dd, int fb_w, int fb_h) {
	if (!sReady || !dd) return;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	fpv_gl3_render(&sUi, dd, fb_w, fb_h);
}

void SaveBmp(const char *path, int w, int h) {
	std::vector<unsigned char> px((size_t)w * h * 3);
	GLint pack = 4;
	glGetIntegerv(GL_PACK_ALIGNMENT, &pack);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	glReadBuffer(GL_BACK);
	glReadPixels(0, 0, w, h, GL_BGR, GL_UNSIGNED_BYTE, px.data());
	glPixelStorei(GL_PACK_ALIGNMENT, pack);
	FILE *f = fopen(path, "wb");
	if (!f) return;
	int row = (w * 3 + 3) & ~3, size = 54 + row * h;
	unsigned char hdr[54] = { 'B', 'M' };
	auto put32 = [&](int at, int v) { for (int i = 0; i < 4; i++) hdr[at + i] = (unsigned char)(v >> (8 * i)); };
	put32(2, size);
	put32(10, 54);
	put32(14, 40);
	put32(18, w);
	put32(22, h); // bottom-up, as glReadPixels gives it
	hdr[26] = 1;
	hdr[28] = 24;
	put32(34, row * h);
	fwrite(hdr, 1, 54, f);
	std::vector<unsigned char> line(row, 0);
	for (int y = 0; y < h; y++) {
		memcpy(line.data(), &px[(size_t)y * w * 3], (size_t)w * 3);
		fwrite(line.data(), 1, row, f);
	}
	fclose(f);
}

} // namespace fpv_mm_gl

#endif
