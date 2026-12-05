// FPV drone mode for Marble Marcher, built on libfpv (Betaflight in the loop). See FPV_DRONE.md.
//
// The marble is the pilot: F7 launches the drone 2 m in front of it, where the game camera looks,
// and the marble waits while the player flies (FPV, chase and line of sight from the marble, V).
// F gives the marble back to the player with the drone left flying, and F7 goes back to it.
// R respawns the drone, Y moves the marble under it (no score for that run).
//
// The world is the fractal itself: libfpv asks for rays around the drone every tick
// (fpv_world_set_raycast_callback_ex) and they are sphere traced through the same distance
// estimator the game's physics and shaders use, so the drone collides with exactly what is drawn.
// Normals are taken over a few centimetres, not the fractal's millimetre detail, whose normals swing
// from ray to ray and give planes that slice through the drone.
//
// On animated levels the fractal moves under the drone: while a drone flies, the animation runs at
// a quarter of its speed (F8 > Fly, "Fractal motion"). The planes from the rays are refreshed every
// frame, and a surface that closes in on the drone (how fast the distance field shrinks at it)
// gives the drone its speed along the normal, so a perched drone rides along (Carry). A drone the
// fractal closes in on from both sides anyway is crushed, as the marble would be: its props break
// and it is pushed out to where there is room.
//
// libfpv works in metres. The game's units scale per level: its gravity is marble_rad * gravity
// per frame at 60 fps, which is taken as 9.81 m/s^2, so a marble is about 1.1 m across.
//
// With a kamikaze build of libfpv (LIBFPV_KAMIKAZE), the drone can carry a warhead (F8 >
// Kamikaze): its blast throws the marble about. What follows the blast is the player's.
// Local development builds only, never in the docs, CI or releases (libfpv's AGENTS.md).
//
// Self test: MM_FPV_TEST=<level name or id>[,chase|los][,sit][,rate=<x>][,secs=<s>][,kamikaze]
// plays the level, launches the drone and flies a scripted autopilot (,sit: leaves it on the
// ground, the fractal moving under it), logging to <config>/fpv_test.log and saving
// fpv_shot*.bmp there. The game quits at the end.
#ifdef FPV_DRONE

#include <GL/glew.h>
#include <libfpv.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <SFML/Audio.hpp>
#include <SFML/Window.hpp>

#include "Gamemodes.h"
#include "Renderer.h"
#include "Scene.h"
#include "Settings.h"
#include "fpv/fpv_mm.h"
#include "fpv/fpv_mm_gl.h"
#if defined(__has_include)
#if __has_include("fpv_build_info.h")
#include "fpv_build_info.h" // generated at build time: version, commit, dirty, branch
#endif
#endif
#ifndef FPV_HOST_BUILD
#define FPV_HOST_BUILD "unknown"
#endif

using Eigen::Vector3f;

namespace fpv_mm {

// --- state ---------------------------------------------------------------------------------------

enum CamMode { CAM_FPV, CAM_CHASE, CAM_LOS, CAM_COUNT };
// buttons in the overlay's Fly tab (F8), the same as the drone keys
enum OverlayAction { ACTION_TOGGLE = 1, ACTION_PILOT, ACTION_RESET, ACTION_CAMERA, ACTION_HERE, ACTION_MORPH };
// the same actions as game controls the pilot can put on the radio (F8 > Radio > "Set up game controls")
enum GameControl { CONTROL_LAUNCH = 1, CONTROL_PILOT, CONTROL_CAMERA, CONTROL_RESET, CONTROL_HERE, CONTROL_COUNT };
enum Press { P_TOGGLE = 1, P_PILOT = 2, P_RESET = 4, P_CAMERA = 8, P_HERE = 16 };

static bool sInited;
static sf::RenderWindow *sWin;
static Scene *sScene;
static Renderer *sRend;
static std::string sConfigDir;
static FILE *sLog;
static sf::Uint64 sGlContext; // the context the GL objects were made in
static bool sGlReady;

static fpv_drone *sDrone;
static fpv_frame sFrame;
static bool sActive, sHaveFrame;
static int sCamMode;
static unsigned sPressed;      // drone keys and buttons since the last update
static bool sPilotView, sPilotMoved;
static int sReportedView = -1;
static float sPilotFeet[3];
static float sSpawnPos[3], sSpawnRot[4];
static double sSpawnSimTime;
static float sWarmup;
static int sLevel = -1;
static float sTime;             // host seconds of flight (paused with the game)
static sf::Clock sClock;
static float sPropAngle[4];
static int sInside;             // ticks the drone's centre has been inside the fractal
static int sActionsShown = -1;
static bool sPaused;

static bool sKeysDown[512];     // keys libfpv was told are down
static bool sEscHeld;           // the Esc that closed the overlay is still down: not the game's

// Fractal motion while a drone flies: a share of the level's own speed
static const float kMorphRates[] = { 0.25f, 0.5f, 1.0f, 0.0f };
static int sMorphChoice;

// Metres per game unit, for this flight (the level's scale)
static float sScale = 1.0f;

#ifdef LIBFPV_KAMIKAZE
enum BoomView { BOOM_NONE, BOOM_SIGNAL_LOST, BOOM_CUTSCENE };
static int sBoom;
static float sBoomTimer, sBoomDuration;
static bool sBoomForever;
static uint32_t sBoomThen;
static float sBoomPos[3];
static float sBoomCamYaw, sBoomCamReach;
static float sBlastAge = -1.0f; // seconds since the blast, for its fireball (-1: none)
static uint32_t sDetonations;
#endif

// self test
static std::string sTestArg;
static bool sTest, sTestSit;
static int sTestCam;
static float sTestRate = -1.0f, sTestSecs = 20.0f, sTestTime, sTestRound = 0.0f;
static int sTestStage, sTestFrames, sTestShot;
static FILE *sTestLog;
static float sTestMinClear = 1e9f;
static int sTestInsideTicks;
static bool sTestKamikaze;

#if defined(__GNUC__)
static void Log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#endif
static void Log(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	char buf[1024];
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (sLog) {
		fprintf(sLog, "%s\n", buf);
		fflush(sLog);
	}
	if (sTestLog) {
		fprintf(sTestLog, "%s\n", buf);
		fflush(sTestLog);
	}
}

static void LogCb(void *, fpv_log_level level, const char *message) {
	if (sLog) {
		fprintf(sLog, "[libfpv] %s\n", message);
		fflush(sLog);
	}
	if (level >= FPV_LOG_INFO) {
		fprintf(stdout, "[libfpv] %s\n", message);
		fflush(stdout);
	}
}

// --- the fractal, for collision ------------------------------------------------------------------
// Scene::DE with its parameters prepared once: the same fold, rotations, scale and shift.

struct Fractal {
	int iters = 0;
	float scale = 1.0f, c1 = 1.0f, s1 = 0.0f, c2 = 1.0f, s2 = 0.0f;
	Vector3f shift = Vector3f::Zero();

	void Set(const FractalParams &p, int iterations) {
		iters = iterations;
		scale = p[0];
		c1 = std::cos(p[1]);
		s1 = std::sin(p[1]);
		c2 = std::cos(p[2]);
		s2 = std::sin(p[2]);
		shift = Vector3f(p[3], p[4], p[5]);
	}

	float DE(const Vector3f &pt) const {
		float x = pt.x(), y = pt.y(), z = pt.z(), w = 1.0f;
		for (int i = 0; i < iters; ++i) {
			x = std::fabs(x);
			y = std::fabs(y);
			z = std::fabs(z);
			float rx = c1 * x + s1 * y, ry = c1 * y - s1 * x;
			x = rx;
			y = ry;
			float a = std::min(x - y, 0.0f);
			x -= a;
			y += a;
			a = std::min(x - z, 0.0f);
			x -= a;
			z += a;
			a = std::min(y - z, 0.0f);
			y -= a;
			z += a;
			float qy = c2 * y + s2 * z, qz = c2 * z - s2 * y;
			y = qy;
			z = qz;
			x = x * scale + shift.x();
			y = y * scale + shift.y();
			z = z * scale + shift.z();
			w *= scale;
		}
		float ax = std::fabs(x) - 6.0f, ay = std::fabs(y) - 6.0f, az = std::fabs(z) - 6.0f;
		float inside = std::min(std::max(std::max(ax, ay), az), 0.0f);
		float mx = std::max(ax, 0.0f), my = std::max(ay, 0.0f), mz = std::max(az, 0.0f);
		return (inside + std::sqrt(mx * mx + my * my + mz * mz)) / std::fabs(w);
	}

	Vector3f Normal(const Vector3f &p, float h) const {
		Vector3f n(DE(p + Vector3f(h, 0, 0)) - DE(p - Vector3f(h, 0, 0)),
		           DE(p + Vector3f(0, h, 0)) - DE(p - Vector3f(0, h, 0)),
		           DE(p + Vector3f(0, 0, h)) - DE(p - Vector3f(0, 0, h)));
		float l = n.norm();
		return l > 1e-12f ? Vector3f(n / l) : Vector3f(0, 1, 0);
	}
};

// The fractal's surface as the drone meets it: its normal over a few centimetres (the frame's arms
// span 20 cm), not the millimetre detail, whose normals swing from one ray to the next and give
// planes that slice through the drone. From just outside, and back along the fine normal.
static const float kNormalScale = 0.04f; // metres
static Vector3f SurfaceNormal(const Vector3f &g, float fine_h);

static float sTestMaxSurface;  // self test: the fastest surface carry (m/s)
static Fractal sFrac;          // the fractal as drawn this frame

static Vector3f SurfaceNormal(const Vector3f &g, float fine_h) {
	Vector3f fine = sFrac.Normal(g, fine_h);
	float h = kNormalScale / sScale;
	Vector3f n = sFrac.Normal(g + fine * h, h);
	// a coarse normal facing into the surface (a crevice narrower than h): the fine one
	return n.dot(fine) > 0.2f ? n : fine;
}
static Fractal sFracBefore, sFracAfter; // half a frame of morph either side, for the surface's speed
static const float kMorphStep = 0.5f;   // morph time (game frames) either side
static const float kMaxSurfaceSpeed = 4.0f; // m/s: faster is a fold flipping, not the surface moving
static const float kCarryReach = 0.1f;      // metres from the frame's centre: a surface there touches it
static bool sAnimated;         // it moves (animated level, motion on, rate > 0)
static uint32_t sTick;         // drone ticks
static const uint32_t kMarbleId = 1;
static Vector3f sLastMarble;   // metres, the previous tick's, for its speed
static bool sHaveLastMarble;
static double sLastCarrySim;   // the frame Carry last saw

// The way out of the fractal from a point inside it (game units): its distance estimate says
// nothing about the depth in there, so search the nearest exit along a few directions. Returns
// the direction, *dist (metres) how far, or a zero vector if there is none within reach.
static Vector3f ExitFrom(const Vector3f &g, float reach_m, float *dist) {
	static const float k = 0.70710678f;
	static const Vector3f dirs[] = { { 0, 1, 0 }, { 1, 0, 0 }, { -1, 0, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, -1, 0 },
	                                 { k, k, 0 }, { -k, k, 0 }, { 0, k, k }, { 0, k, -k }, { k, 0, k }, { k, 0, -k },
	                                 { -k, 0, k }, { -k, 0, -k }, { k, -k, 0 }, { -k, -k, 0 }, { 0, -k, k }, { 0, -k, -k } };
	const float step = 0.02f;
	for (float s = step; s <= reach_m; s += step) {
		for (const Vector3f &d : dirs) {
			if (sFrac.DE(g + d * (s / sScale)) > 0.0f) {
				*dist = s;
				return d;
			}
		}
	}
	*dist = reach_m;
	return Vector3f::Zero();
}

// The marble: a sphere, solid for the drone too
static float MarbleDE(const Vector3f &g) {
	return (g - sScene->marble_pos).norm() - sScene->marble_rad;
}

// How far along the ray (metres) the fractal or the marble is, or -1. *what: 0 fractal, 1 marble.
// *normal: facing the ray's origin. Sphere tracing, with a hit threshold that grows with the
// distance (a far wall needs less precision than the one the drone touches).
// marble: the marble counts (not for placing things around it)
static float Trace(const Vector3f &origin_m, const Vector3f &dir, float max_m, Vector3f *normal, int *what,
                   bool marble = true) {
	const Vector3f o = origin_m / sScale;
	const float tmax = max_m / sScale;
	float t = 0.0f;
	for (int i = 0; i < 300; i++) {
		Vector3f p = o + dir * t;
		float df = sFrac.DE(p), dm = marble ? MarbleDE(p) : 1e10f, d = std::min(df, dm);
		float eps = (0.002f + 0.002f * t * sScale) / sScale;
		if (d < eps) {
			if (i == 0 && d < 0.0f) {
				// inside: a plane at the ray's origin that pushes the drone out the nearest way
				if (normal) {
					float dist;
					Vector3f out = df < dm ? ExitFrom(p, 0.5f, &dist) : Vector3f((p - sScene->marble_pos).normalized());
					*normal = out.squaredNorm() > 0.5f ? out : Vector3f(-dir);
				}
				if (what) *what = df < dm ? 0 : 1;
				return 0.0f;
			}
			Vector3f n = df < dm ? SurfaceNormal(p, std::max(eps, 0.002f / sScale))
			                     : Vector3f((p - sScene->marble_pos).normalized());
			if (n.dot(dir) > 0.0f) n = -n;
			if (normal) *normal = n;
			if (what) *what = df < dm ? 0 : 1;
			return t * sScale;
		}
		t += d;
		if (t > tmax) return -1.0f;
	}
	return -1.0f;
}

static int RaycastCb(void *, const float origin[3], const float direction[3], float max_distance, fpv_raycast_hit_ex *out) {
	if (!sScene) return 0;
	Vector3f o(origin[0], origin[1], origin[2]), d(direction[0], direction[1], direction[2]);
	float len = d.norm();
	if (len < 1e-9f) return 0;
	d /= len;
	Vector3f n;
	int what = 0;
	float t = Trace(o, d, max_distance, &n, &what);
	if (t < 0.0f) return 0;
	// (no poses: a moving surface's plane is refreshed every tick, and Carry moves the drone with it)
	uint32_t size = out->struct_size;
	out->hit.distance = t;
	out->hit.normal[0] = n.x();
	out->hit.normal[1] = n.y();
	out->hit.normal[2] = n.z();
	out->hit.material = 0;
	out->hit.object_id = 0;
	if (size >= offsetof(fpv_raycast_hit_ex, flags) + sizeof(out->flags)) out->flags = 0;
	if (what == 1) out->hit.object_id = kMarbleId;
	return 1;
}

// the fractal as it is this frame, before rays are cast
static void PrepareWorld() {
	sFrac.Set(sScene->frac_params_smooth, sScene->level_copy.FractalIter);
	const Level &l = sScene->level_copy;
	bool moves = l.anim_1 != 0.0f || l.anim_2 != 0.0f || l.anim_3 != 0.0f;
	sAnimated = moves && !sScene->IsMotionDisabled() && sScene->morph_rate > 0.0f;
	if (sAnimated) {
		float m = sScene->morph_time;
		sFracBefore.Set(sScene->FracParamsAt(m - kMorphStep), sScene->level_copy.FractalIter);
		sFracAfter.Set(sScene->FracParamsAt(m + kMorphStep), sScene->level_copy.FractalIter);
	}
}

// --- helpers -------------------------------------------------------------------------------------

static Vector3f V(const float *f) {
	return Vector3f(f[0], f[1], f[2]);
}

static void Put(float *f, const Vector3f &v) {
	f[0] = v.x();
	f[1] = v.y();
	f[2] = v.z();
}

// metres per game unit: the level's gravity is 9.81 m/s^2
static float LevelScale() {
	const Level &l = sScene->level_copy;
	float g = l.gravity > 1e-6f ? l.gravity : 0.005f;
	float rad = l.marble_rad > 1e-6f ? l.marble_rad : 0.035f;
	float metres_per_radius = 9.81f / (g * 3600.0f);
	metres_per_radius = std::max(0.25f, std::min(2.0f, metres_per_radius));
	return metres_per_radius / rad;
}

// Up at a point (game units or metres alike): on planet levels away from the planet's centre, the
// origin, as the marble falls (Scene::UpdateMarble); +Y elsewhere.
static Vector3f UpAt(const Vector3f &p) {
	if (!sScene->level_copy.planet) return Vector3f(0, 1, 0);
	float l = p.norm();
	return l > 1e-6f ? Vector3f(p / l) : Vector3f(0, 1, 0);
}

static Vector3f MarbleUp() {
	return UpAt(sScene->marble_pos);
}

// Two directions across `up`, at right angles: X and Z when up is +Y.
static void Across(const Vector3f &up, Vector3f *a, Vector3f *b) {
	Vector3f x = Vector3f(1, 0, 0) - up * up.x();
	if (x.squaredNorm() < 1e-4f) x = Vector3f(0, 0, 1) - up * up.z();
	*a = x.normalized();
	*b = a->cross(up);
}

// The drone's gravity: the level's 9.81 m/s^2 towards the planet's centre at the drone on planet
// levels, libfpv's default (down) elsewhere. Every tick, as the drone flies round the planet.
static void SetGravity(const Vector3f &at) {
	if (!sScene->level_copy.planet) {
		fpv_world_set_gravity(nullptr);
		return;
	}
	float g[3];
	Put(g, UpAt(at) * -9.81f);
	fpv_world_set_gravity(g);
}

static Vector3f MarbleFeet() {
	return (sScene->marble_pos - MarbleUp() * sScene->marble_rad) * sScale;
}

// Where the game camera looks, across the marble's up
static Vector3f LookForward() {
	if (sScene->level_copy.planet) {
		Vector3f up = MarbleUp();
		const Eigen::Matrix4f &cam = sScene->GetCamMat();
		Vector3f f = -cam.block<3, 1>(0, 2);
		f -= up * f.dot(up);
		if (f.squaredNorm() < 1e-6f) { // straight down: the screen's up
			f = cam.block<3, 1>(0, 1);
			f -= up * f.dot(up);
		}
		return f.squaredNorm() < 1e-6f ? up.unitOrthogonal() : Vector3f(f.normalized());
	}
	float a = sScene->GetCamLookX();
	return Vector3f(-std::sin(a), 0.0f, -std::cos(a));
}

// local forward (-Z) to `forward` and local up (+Y) to `up`; a yaw about +Y when up is +Y
static void QuatFacing(const Vector3f &forward, const Vector3f &up, float q[4]) {
	Vector3f right = forward.cross(up);
	if (right.squaredNorm() < 1e-8f) right = up.unitOrthogonal();
	right.normalize();
	Eigen::Matrix3f m;
	m.col(0) = right;
	m.col(1) = up;
	m.col(2) = right.cross(up); // backward (+Z)
	Eigen::Quaternionf r(m);
	r.normalize();
	q[0] = r.x();
	q[1] = r.y();
	q[2] = r.z();
	q[3] = r.w();
}

static Vector3f QuatRotate(const float *q, const Vector3f &v) {
	Vector3f u(q[0], q[1], q[2]);
	float s = q[3];
	return 2.0f * u.dot(v) * u + (s * s - u.dot(u)) * v + 2.0f * s * u.cross(v);
}

static bool DirExists(const std::string &p) {
	struct stat st;
	return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFDIR);
}

static void PlayBounce(float speed) {
	// the marble's own bounce sounds, quieter from the pilot
	float vol = SETTINGS.stg.fx_volume;
	if (sReportedView == FPV_VIEW_LOS || sReportedView == FPV_VIEW_PILOT || (sFrame.flags & FPV_DRONE_HEARD_FROM_PILOT)) {
		float d = (V(sFrame.position) - V(sFrame.los_camera.position)).norm();
		vol *= std::min(1.0f, 6.0f / std::max(d, 1.0f));
	}
	if (speed > 6.0f) {
		sScene->sound_bounce1.setVolume(vol);
		sScene->sound_bounce1.play();
	} else if (speed > 3.0f) {
		sScene->sound_bounce2.setVolume(vol);
		sScene->sound_bounce2.play();
	} else if (speed > 1.0f) {
		sScene->sound_bounce3.setVolume(vol * std::min(1.0f, speed / 3.0f));
		sScene->sound_bounce3.play();
	}
}

// --- audio -----------------------------------------------------------------------------------------

// libfpv's drone sound (the motors, the beeper), at the game's effects volume. Only while a drone
// is out: fpv_drone_delete leaves libfpv's synth on the last frame's sound, so a recall (Y, the
// toggle) would keep its motors or a beeper that was on going until the next launch.
static std::atomic<bool> sSoundOn{ false }; // SFML pulls on its own thread

class DroneSound : public sf::SoundStream {
public:
	void Start() {
		initialize(2, 44100);
		play();
	}

private:
	float buf[1024 * 2];
	sf::Int16 out[1024 * 2];
	bool onGetData(Chunk &data) override {
		if (sSoundOn.load(std::memory_order_relaxed)) fpv_audio_read(buf, 1024);
		else std::fill(buf, buf + 1024 * 2, 0.0f);
		for (int i = 0; i < 1024 * 2; i++) {
			float s = buf[i] * 32767.0f;
			out[i] = (sf::Int16)std::max(-32768.0f, std::min(32767.0f, s));
		}
		data.samples = out;
		data.sampleCount = 1024 * 2;
		return true;
	}
	void onSeek(sf::Time) override {}
};
static DroneSound *sSound;

// --- libfpv setup ----------------------------------------------------------------------------------

#ifdef FPV_BF_CONFIG
// the build's Betaflight `diff all`, imported once per data dir so the player's later edits are kept
static void ImportBfConfig(const std::string &dir) {
	std::string marker = dir + "/bf_config_imported";
	if (FILE *f = fopen(marker.c_str(), "rb")) {
		fclose(f);
		return;
	}
	FILE *f = fopen(FPV_BF_CONFIG, "rb");
	if (!f) {
		Log("Betaflight config %s not found", FPV_BF_CONFIG);
		return;
	}
	std::string diff;
	char chunk[4096];
	size_t n;
	while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) diff.append(chunk, n);
	fclose(f);
	if (fpv_import_betaflight_diff(diff.c_str(), nullptr) == FPV_OK) {
		if (FILE *m = fopen(marker.c_str(), "wb")) fclose(m);
		Log("imported Betaflight config %s", FPV_BF_CONFIG);
	} else {
		Log("Betaflight config %s: %s", FPV_BF_CONFIG, fpv_last_error());
	}
}
#endif

static void SetControls() {
	static const struct { uint32_t id; const char *name, *label; } controls[] = {
		{ CONTROL_LAUNCH, "marblemarcher.drone_launch", "Launch / recall the drone, back to it from the marble" },
		{ CONTROL_PILOT, "marblemarcher.pilot_view", "Back to the marble, the drone left flying (and back)" },
		{ CONTROL_CAMERA, "marblemarcher.drone_camera", "Camera: FPV / chase / line of sight" },
		{ CONTROL_RESET, "marblemarcher.drone_reset", "Repair and respawn the drone" },
		{ CONTROL_HERE, "marblemarcher.move_marble_here", "Move the marble here" },
	};
	fpv_control_desc c[CONTROL_COUNT - 1];
	memset(c, 0, sizeof(c));
	for (int i = 0; i < CONTROL_COUNT - 1; i++) {
		c[i].struct_size = sizeof(c[i]);
		c[i].id = controls[i].id;
		c[i].name = controls[i].name;
		c[i].label = controls[i].label;
		c[i].kind = FPV_CONTROL_INSTANT;
		c[i].key = 0; // the keys are the game's (F7, F, V, R, Y)
		c[i].gamepad_button = FPV_GAMEPAD_NONE;
	}
	if (fpv_controls_set(c, CONTROL_COUNT - 1) != FPV_OK) Log("fpv_controls_set: %s", fpv_last_error());
}

// Whether the libfpv this game runs with is a kamikaze build (1), a plain one (0), or unknown (-1).
// libfpv.h lays fpv_frame out differently with LIBFPV_KAMIKAZE (12 radio channels instead of 10),
// so a libfpv of the other kind would fill every frame 8 bytes off from where the game reads it.
static int LibfpvKamikaze() {
#if defined(_WIN32)
	HMODULE lib = GetModuleHandleA("libfpv.dll");
	if (!lib) return -1;
	return GetProcAddress(lib, "fpv_kamikaze_poll_detonation") != nullptr;
#else
#if defined(__APPLE__)
	void *lib = dlopen("libfpv.0.dylib", RTLD_LAZY | RTLD_NOLOAD);
#else
	void *lib = dlopen("libfpv.so.0", RTLD_LAZY | RTLD_NOLOAD);
#endif
	if (!lib) return -1;
	int k = dlsym(lib, "fpv_kamikaze_poll_detonation") != nullptr;
	dlclose(lib);
	return k;
#endif
}

static void ParseTest() {
	const char *t = getenv("MM_FPV_TEST");
	if (!t || !*t) return;
	sTest = true;
	sTestArg = t;
	sTestCam = strstr(t, "chase") ? CAM_CHASE : strstr(t, "los") ? CAM_LOS : CAM_FPV;
	sTestSit = strstr(t, "sit") != nullptr;
	if (const char *r = strstr(t, "rate=")) sTestRate = (float)atof(r + 5);
	if (const char *s = strstr(t, "secs=")) sTestSecs = (float)atof(s + 5);
	if (const char *r = strstr(t, "round=")) sTestRound = (float)atof(r + 6);
	sTestKamikaze = strstr(t, "kamikaze") != nullptr;
	std::string path = sConfigDir + "/fpv_test.log";
	sTestLog = fopen(path.c_str(), "w");
}

void Init(sf::RenderWindow &window, Scene &scene, Renderer &renderer, const std::string &config_dir) {
	if (sInited) return;
	sWin = &window;
	sScene = &scene;
	sRend = &renderer;
	sConfigDir = config_dir;
	std::string logPath = config_dir + "/fpv.log";
	sLog = fopen(logPath.c_str(), "w");
	ParseTest();
#ifdef LIBFPV_KAMIKAZE
	const int gameKamikaze = 1;
#else
	const int gameKamikaze = 0;
#endif
	int libKamikaze = LibfpvKamikaze();
	if (libKamikaze >= 0 && libKamikaze != gameKamikaze) {
		fprintf(stderr, "fpv: libfpv is a %s build but this game was built for a %s one: no drone (build with FPV_KAMIKAZE=%s)\n",
		        libKamikaze ? "kamikaze" : "plain", gameKamikaze ? "kamikaze" : "plain", libKamikaze ? "ON" : "OFF");
		Log("libfpv is a %s build but this game was built for a %s one: not initialised", libKamikaze ? "kamikaze" : "plain",
		    gameKamikaze ? "kamikaze" : "plain");
		return;
	}

	char shared[1024];
	std::string dir = config_dir + "/libfpv-data";
	bool fresh = !DirExists(dir);
	if (fpv_shared_data_dir(shared, sizeof(shared)) == FPV_OK) {
		dir = shared;
		fresh = !DirExists(dir);
	} else {
		Log("fpv_shared_data_dir: %s, using %s", fpv_last_error(), dir.c_str());
	}

	fpv_global_config cfg;
	fpv_global_config_defaults(&cfg);
	cfg.data_dir = dir.c_str();
	cfg.coords = fpv_coords_preset(FPV_COORDS_Y_UP_RIGHT_HANDED, 1.0f); // metres (see LevelScale)
	cfg.log = LogCb;
	cfg.flags |= FPV_INIT_VIDEO_FEED; // fpv_video_gl3.h draws the goggles
	cfg.host_name = "MarbleMarcher-fpv";
	cfg.host_build = FPV_HOST_BUILD;
	cfg.host_url = "https://github.com/libfpv/MarbleMarcher-fpv";
	if (fpv_global_init(&cfg) != FPV_OK) {
		fprintf(stderr, "fpv: libfpv init failed: %s\n", fpv_last_error());
		Log("libfpv init failed: %s, data dir %s", fpv_last_error(), dir.c_str());
		return;
	}
	Log("libfpv %s ready, data dir %s, build %s", fpv_version_string(), dir.c_str(), FPV_HOST_BUILD);
#ifdef FPV_BF_CONFIG
	if (fresh) ImportBfConfig(dir);
#endif
	(void)fresh;
	// the marble can't walk with a far drone nor hold a radio: no stand-in, no pose
	fpv_pilot_set_support(0, 0.0f, 0.0f);
	SetControls();
#ifdef LIBFPV_KAMIKAZE
	fpv_kamikaze_set_ending_support((1u << FPV_KAMIKAZE_VIEW_SIGNAL_LOST) | (1u << FPV_KAMIKAZE_VIEW_CUTSCENE),
	                                (1u << FPV_KAMIKAZE_THEN_RESPAWN) | (1u << FPV_KAMIKAZE_THEN_RECALL)
	                                    | (1u << FPV_KAMIKAZE_THEN_NOTHING),
	                                FPV_KAMIKAZE_VIEW_SIGNAL_LOST, FPV_KAMIKAZE_THEN_RESPAWN);
	if (sTestKamikaze) fpv_kamikaze_set_installed(1);
#endif
	fpv_world_set_raycast_callback_ex(RaycastCb, nullptr);
	fpv_audio_configure(44100, 2);
	sSound = new DroneSound();
	sSound->Start();
	Log("GL: %s / %s / %s", (const char *)glGetString(GL_VENDOR), (const char *)glGetString(GL_RENDERER),
	    (const char *)glGetString(GL_VERSION));
	sGlContext = sf::Context::getActiveContextId();
	sGlReady = fpv_mm_gl::Init();
	sInited = true;
	printf("fpv: libfpv %s ready, data in %s\n", fpv_version_string(), dir.c_str());
	if (sTest) Log("fpv test: %s", sTestArg.c_str());
}

static void Recall();

void Shutdown() {
	if (!sInited) return;
	if (sActive) Recall();
	if (sSound) {
		sSound->stop();
		delete sSound;
		sSound = nullptr;
	}
	fpv_global_terminate();
	sInited = false;
	if (sLog) fclose(sLog);
	if (sTestLog) fclose(sTestLog);
	sLog = sTestLog = nullptr;
}

// --- flights ---------------------------------------------------------------------------------------

static bool Playable() {
	return game_mode == PLAYING && sScene->GetMode() == Scene::MARBLE && !sScene->IsLevelEditor() &&
	       !sScene->IsFreeCamera();
}

static void ReleaseKeys() {
	for (int k = 0; k < 512; k++) {
		if (sKeysDown[k]) {
			fpv_input_key(k, 0);
			sKeysDown[k] = false;
		}
	}
}

// the game's own key state: nothing held (the marble stops being pushed)
static void ClearGameKeys() {
	for (int i = 0; i < sf::Keyboard::KeyCount; i++) {
		all_keys[i] = false;
		io_state.keys[i] = false;
	}
	mouse_clicked = false;
}

// Where a drone starts, as the other libfpv games place it: 2 m in front of the marble where the
// camera looks, on whatever a ray straight down from up to 2 m above the marble's feet hits within
// 6 m, upright and facing that way. A fractal has bumps and overhangs everywhere, so the spot must
// also leave room for the drone: closer to the marble, or to its sides, if not. Without any (a
// drop all round), it starts at the feet's height in front and falls.
static const float kDroneRoom = 0.16f; // metres around the frame's centre, which sits 5 cm up

// Room for the drone around a centre (metres): outside the fractal, nothing within kDroneRoom along
// the axes and diagonals. (The distance estimate alone underestimates a lot near the fractal's
// detail: it would find no room anywhere.)
static bool HasRoom(const Vector3f &c, const Vector3f &up) {
	if (sFrac.DE(c / sScale) <= 0.0f) return false;
	const float k = 0.70710678f;
	Vector3f a, b;
	Across(up, &a, &b);
	const Vector3f dirs[] = { up, a, -a, b, -b, (a + b) * k, (a - b) * k, (b - a) * k, -(a + b) * k };
	for (const Vector3f &d : dirs) {
		float t = Trace(c, d, kDroneRoom, nullptr, nullptr, false);
		if (t >= 0.0f) return false;
	}
	return true;
}

// Heights are along `up` (the marble's: away from the planet's centre on planet levels).
static bool SpawnAt(const Vector3f &at, const Vector3f &feet, const Vector3f &up, Vector3f *out) {
	// out of the solid and with room: up from just above the feet's height
	const float feetH = feet.dot(up);
	Vector3f p = at + up * (feetH + 0.1f - at.dot(up));
	int i = 0;
	for (; i < 50 && !HasRoom(p, up); i++) p += up * 0.05f;
	if (i == 50) return false;
	// not on top of an overhang the marble is under: from just below its underside
	float top = 2.0f - (p.dot(up) - feetH);
	if (top > 0.0f) {
		float c = Trace(p, up, top, nullptr, nullptr, false);
		if (c >= 0.0f) top = std::max(0.0f, c - kDroneRoom);
		p += up * top;
	}
	float d = Trace(p, -up, (p.dot(up) - feetH) + 4.0f, nullptr, nullptr, false);
	if (d < 0.0f) return false;
	// the frame's bottom on the ground, its centre a few centimetres up with room around it
	Vector3f spawn = p - up * (d - 0.01f);
	if (!HasRoom(spawn + up * 0.06f, up)) {
		// a dip too narrow for it, or bumps around: as low above it as there is room, and it settles
		Vector3f c = p;
		while ((c - spawn).dot(up) - 0.02f > 0.06f && HasRoom(c - up * 0.02f, up)) c -= up * 0.02f;
		spawn = c - up * 0.06f;
	}
	*out = spawn;
	return true;
}

static void PlaceSpawn(float pos[3], float rot[4]) {
	PrepareWorld();
	Vector3f up = MarbleUp(), feet = MarbleFeet(), f = LookForward(), right = f.cross(up).normalized();
	float r = sScene->marble_rad * sScale;
	// a wall in front, at the marble's middle and top
	float ahead = 2.0f;
	for (float h : { r, 2.0f * r }) {
		float d = Trace(feet + up * h, f, ahead + 0.3f, nullptr, nullptr, false);
		if (d >= 0.0f) ahead = std::min(ahead, d - 0.3f);
	}
	// not on the marble itself: its radius and the drone's half width from its centre at least
	float minAhead = std::min(2.0f, r + 0.3f);
	ahead = std::max(ahead, minAhead);
	const Vector3f tries[] = { f * ahead, f * minAhead, (f + right).normalized() * minAhead,
	                           (f - right).normalized() * minAhead, right * minAhead, -right * minAhead,
	                           -f * minAhead };
	Vector3f spawn;
	bool found = false;
	for (const Vector3f &t : tries) {
		if ((found = SpawnAt(feet + t, feet, up, &spawn))) break;
	}
	if (!found) {
		spawn = feet + f * ahead;
		Log("spawn: no room around the marble, the drone starts in the air");
	}
	Put(pos, spawn);
	QuatFacing(f, UpAt(spawn), rot);
}

static void SetMorphRate() {
	float rate = sTestRate >= 0.0f ? sTestRate : kMorphRates[sMorphChoice];
	sScene->morph_rate = sActive ? rate : 1.0f;
}

static void Deploy() {
	sScale = LevelScale();
	sHaveLastMarble = false;
	fpv_drone_desc desc;
	fpv_drone_desc_defaults(&desc);
	PlaceSpawn(desc.position, desc.rotation);
	SetGravity(V(desc.position));
	Vector3f feet = MarbleFeet();
	Put(sPilotFeet, feet);
	Put(desc.pilot_position, feet);
	if (fpv_drone_create(&desc, &sDrone) != FPV_OK) {
		fprintf(stderr, "fpv: drone: %s\n", fpv_last_error());
		Log("drone: %s", fpv_last_error());
		sDrone = nullptr;
		return;
	}
	memcpy(sSpawnPos, desc.position, sizeof(sSpawnPos));
	memcpy(sSpawnRot, desc.rotation, sizeof(sSpawnRot));
	fpv_gps_set_home(sPilotFeet);

	memset(&sFrame, 0, sizeof(sFrame));
	sFrame.struct_size = sizeof(sFrame);
	// the first frames after creation can still show the origin or the previous drone (the
	// simulation clock is global): the spawn pose and the game camera until 50 ms have passed
	fpv_drone_tick(sDrone, 0.0f, &sFrame);
	sSpawnSimTime = sFrame.sim_time;
	sWarmup = 0.0f;
	memcpy(sFrame.position, desc.position, sizeof(desc.position));
	memcpy(sFrame.rotation, desc.rotation, sizeof(desc.rotation));
	sHaveFrame = false;
#ifdef LIBFPV_KAMIKAZE
	fpv_detonation d;
	d.struct_size = sizeof(d);
	while (fpv_kamikaze_poll_detonation(&d)) d.struct_size = sizeof(d); // the previous drone's
	sBoom = BOOM_NONE;
#endif
	sActive = true;
	sSoundOn = true;
	sCamMode = sTest ? sTestCam : CAM_FPV;
	sPilotView = sPilotMoved = false;
	sLevel = sScene->GetLevel();
	sInside = 0;
	sTime = 0.0f;
	ClearGameKeys();
	SetMorphRate();
	Log("launch on level %d '%s': %.2f m per game unit, marble %.2f m across, drone at %.2f %.2f %.2f, %s fractal",
	    sLevel, sScene->level_copy.txt.c_str(), sScale, sScene->level_copy.marble_rad * 2.0f * sScale, desc.position[0],
	    desc.position[1], desc.position[2], sAnimated ? "a moving" : "a still");
}

static void Recall() {
	if (!sActive) return;
	ReleaseKeys();
	if (sDrone) fpv_drone_delete(sDrone);
	sDrone = nullptr;
	fpv_world_set_gravity(nullptr);
	sActive = sHaveFrame = sPilotView = false;
	sSoundOn = false;
	sReportedView = -1;
	fpv_audio_set_listener(nullptr, nullptr);
	fpv_set_paused(0);
	sPaused = false;
	sHaveLastMarble = false;
	sScene->drone_draw.visible = false;
	sScene->view_override.active = false;
	SetMorphRate();
#ifdef LIBFPV_KAMIKAZE
	sBoom = BOOM_NONE;
#endif
	Log("recalled");
}

// R, and the kamikaze ending's respawn: at the launch point, or in front of the marble where it is
// now once the player has rolled it about in the pilot view
static void Respawn() {
	if (sPilotMoved) PlaceSpawn(sSpawnPos, sSpawnRot);
	fpv_drone_repair(sDrone);
	fpv_drone_reset(sDrone, sSpawnPos, sSpawnRot);
	sInside = 0;
}

static void ToPilot() {
	sPilotView = true;
	sPilotMoved = true;
	ReleaseKeys(); // the keyboard is the marble's now
	Log("pilot view: back to the marble, the drone left at %.1f %.1f %.1f", sFrame.position[0], sFrame.position[1],
	    sFrame.position[2]);
}

static void BackToDrone() {
	sPilotView = false;
	ClearGameKeys();
	fpv_audio_set_listener(nullptr, nullptr);
	Log("pilot view over: back to the drone");
}

// Y: the marble on the ground under the drone, the flight over (and no score for this run: the
// marble didn't roll there)
static bool MoveMarbleHere() {
	PrepareWorld();
	Vector3f p = V(sFrame.position), n, up = UpAt(p);
	int what = 0;
	float d = Trace(p + up * 0.5f, -up, 60.0f, &n, &what, false);
	float r = sScene->marble_rad;
	Vector3f g;
	if (d >= 0.0f && what == 0) {
		Vector3f hit = (p + up * (0.5f - d)) / sScale;
		if (n.dot(up) < 0.2f) n = up;
		g = hit + n * (r * 1.05f);
	} else {
		g = p / sScale;
	}
	// not inside the fractal: up until there is room for the marble
	PrepareWorld();
	for (int i = 0; i < 50 && sFrac.DE(g) < r; i++) g += up * (r * 0.25f);
	Log("move the marble here: %.2f %.2f %.2f (game units)", g.x(), g.y(), g.z());
	Recall();
	sScene->marble_pos = g;
	sScene->marble_vel.setZero();
	sScene->EnbaleCheats(); // not a run for the high scores
	return true;
}

// --- views -----------------------------------------------------------------------------------------

static bool CameraActive() {
	return sActive && sHaveFrame && !sPilotView;
}

static bool GogglesView() {
	if (!CameraActive()) return false;
#ifdef LIBFPV_KAMIKAZE
	if (sBoom != BOOM_NONE) return sBoom == BOOM_SIGNAL_LOST;
#endif
	return sCamMode == CAM_FPV;
}

static fpv_view CurrentView() {
	if (sPilotView) return FPV_VIEW_PILOT;
#ifdef LIBFPV_KAMIKAZE
	if (sBoom == BOOM_SIGNAL_LOST) return FPV_VIEW_FPV;
	if (sBoom == BOOM_CUTSCENE) return FPV_VIEW_CHASE;
#endif
	return sCamMode == CAM_CHASE ? FPV_VIEW_CHASE : sCamMode == CAM_LOS ? FPV_VIEW_LOS : FPV_VIEW_FPV;
}

static void LookAt(fpv_camera &c, const Vector3f &target) {
	Vector3f f = (target - V(c.position)).normalized();
	Vector3f r = f.cross(UpAt(target));
	if (r.norm() < 1e-4f) r = f.unitOrthogonal();
	r.normalize();
	Vector3f u = r.cross(f);
	Put(c.forward, f);
	Put(c.up, u);
	Put(c.right, r);
}

#ifdef LIBFPV_KAMIKAZE
// the cutscene: on the marble's side of the blast, up to 9 m back and 3.5 m up (short of the
// fractal), turning slowly around it
static void BoomCameraStart() {
	Vector3f b = V(sBoomPos), m = MarbleFeet(), up = UpAt(b), ex, ez;
	Across(up, &ex, &ez);
	float dx = (m - b).dot(ex), dz = (m - b).dot(ez);
	sBoomCamYaw = dx * dx + dz * dz > 0.01f ? std::atan2(dx, dz) : 0.0f;
	Vector3f dir = ex * (std::sin(sBoomCamYaw) * 9.0f) + up * 3.5f + ez * (std::cos(sBoomCamYaw) * 9.0f);
	float len = dir.norm();
	PrepareWorld();
	float d = Trace(b + up * 0.5f, dir / len, len, nullptr, nullptr, false);
	sBoomCamReach = d < 0.0f ? 1.0f : std::max(0.25f, (d - 0.4f) / len);
}

static const fpv_camera *BoomCamera() {
	static fpv_camera c;
	float t = sBoomTimer, yaw = sBoomCamYaw + 0.06f * t;
	Vector3f b = V(sBoomPos), up = UpAt(b), ex, ez;
	Across(up, &ex, &ez);
	Vector3f p = b + ex * (std::sin(yaw) * 9.0f * sBoomCamReach) + up * (0.5f + 3.5f * sBoomCamReach) +
	             ez * (std::cos(yaw) * 9.0f * sBoomCamReach);
	float shake = t < 0.8f ? (0.8f - t) * 0.2f : 0.0f;
	p += Vector3f(std::cos(t * 47.0f), std::sin(t * 61.0f), 0.0f) * shake;
	Put(c.position, p);
	LookAt(c, b + up * 0.6f);
	c.fov_y_degrees = 50.0f;
	c.near_plane = 0.05f;
	return &c;
}
#endif

static const fpv_camera *ActiveCamera() {
	if (!CameraActive()) return nullptr;
#ifdef LIBFPV_KAMIKAZE
	if (sBoom == BOOM_SIGNAL_LOST) return &sFrame.camera;
	if (sBoom == BOOM_CUTSCENE) return BoomCamera();
#endif
	switch (sCamMode) {
	case CAM_CHASE: return &sFrame.chase_camera;
	case CAM_LOS: return &sFrame.los_camera;
	default: return &sFrame.camera;
	}
}

static bool VideoFeedResolution() {
	return (sFrame.video_feed.flags & FPV_VIDEO_FEED_RESOLUTION) != 0;
}

// libfpv widens the FPV camera's FOV for the fisheye at its aspect_hint; redo it for the window's
// aspect, so the distorted picture's edges show the FOV the player chose (INTEGRATION.md)
static float CameraFov(const fpv_camera *c) {
	float fov = c->fov_y_degrees;
	if (c == &sFrame.camera && GogglesView() && VideoFeedResolution()) return fov; // the camera's aspect, bars
	sf::Vector2u ws = sWin->getSize();
	float aspect = ws.y ? (float)ws.x / (float)ws.y : 0.0f;
	if (c != &sFrame.camera || (c->distortion_k1 == 0.0f && c->distortion_k2 == 0.0f) || c->aspect_hint <= 0.0f ||
	    aspect <= 0.0f || c->distortion_zoom <= 0.0f)
		return fov;
	float r2h = 1.0f / (1.0f + c->aspect_hint * c->aspect_hint), r2a = 1.0f / (1.0f + aspect * aspect);
	float edgeHint = 1.0f + c->distortion_k1 * r2h + c->distortion_k2 * r2h * r2h;
	float edgeReal = 1.0f + c->distortion_k1 * r2a + c->distortion_k2 * r2a * r2a;
	if (edgeReal <= 0.0f) return fov;
	fov = std::atan(std::tan(fov * (3.14159265f / 360.0f)) * edgeHint / edgeReal) * (360.0f / 3.14159265f);
	return std::min(fov, 170.0f);
}

static void UpdateViewAndPilot() {
	fpv_view view = CurrentView();
	if ((int)view != sReportedView) {
		sReportedView = view;
		fpv_set_view(view);
		if (view != FPV_VIEW_PILOT) fpv_audio_set_listener(nullptr, nullptr);
	}
	if (view == FPV_VIEW_PILOT) {
		// the game camera is the ear
		const Eigen::Matrix4f &m = sScene->GetCamMat();
		Vector3f pos = m.block<3, 1>(0, 3) * sScale;
		float r[3][3];
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++) r[i][j] = m(i, j); // columns: right, up, back
		Eigen::Matrix3f rot;
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++) rot(i, j) = r[i][j];
		Eigen::Quaternionf q(rot);
		q.normalize();
		float p[3] = { pos.x(), pos.y(), pos.z() }, qq[4] = { q.x(), q.y(), q.z(), q.w() };
		fpv_audio_set_listener(p, qq);
	}
	Vector3f feet = MarbleFeet();
	if ((feet - V(sPilotFeet)).squaredNorm() > 0.01f) {
		Put(sPilotFeet, feet);
		fpv_drone_set_pilot_position(sDrone, sPilotFeet);
		fpv_gps_set_home(sPilotFeet);
	}
}

// --- kamikaze --------------------------------------------------------------------------------------

#ifdef LIBFPV_KAMIKAZE
static const char *const kThenNames[] = { "respawn", "recall", "nothing" };

// the view after the blast is over (or skipped): what the player chose for then; true once the
// marble has taken over
static bool BoomThen() {
	switch (sBoomThen) {
	case FPV_KAMIKAZE_THEN_RECALL:
		Log("kamikaze: then recall, the marble takes over");
		Recall();
		return true;
	case FPV_KAMIKAZE_THEN_NOTHING:
		if (sBoom == BOOM_NONE) sBoom = BOOM_SIGNAL_LOST;
		sBoomForever = true;
		return false;
	default:
		Log("kamikaze: then respawn, a new drone");
		Respawn();
		sBoom = BOOM_NONE;
		return false;
	}
}

// the blast throws the marble (8 m around, up to 6 m/s) and shows a fireball
static void Blast(const Vector3f &at) {
	sBlastAge = 0.0f;
	sScene->sound_shatter.setVolume(SETTINGS.stg.fx_volume);
	sScene->sound_shatter.play();
	Vector3f m = sScene->marble_pos * sScale, d = m - at;
	float dist = d.norm();
	if (dist < 8.0f) {
		Vector3f dir = dist > 0.01f ? Vector3f(d / dist) : Vector3f(0, 1, 0);
		dir = (dir + UpAt(at) * 0.5f).normalized();
		float speed = 6.0f * (1.0f - dist / 8.0f); // m/s
		sScene->marble_vel += dir * (speed / sScale / 60.0f);
		Log("kamikaze: the marble %.1f m away thrown at %.1f m/s", dist, speed);
	}
}

static bool KamikazeUpdate(float dt) {
	fpv_detonation d;
	memset(&d, 0, sizeof(d));
	d.struct_size = sizeof(d);
	while (fpv_kamikaze_poll_detonation(&d)) {
		sDetonations++;
		Put(sBoomPos, V(d.position));
		Log("BOOM (cause %d) at %.1f %.1f %.1f", d.cause, d.position[0], d.position[1], d.position[2]);
		Blast(V(d.position));
		fpv_kamikaze_config kc;
		memset(&kc, 0, sizeof(kc));
		kc.struct_size = sizeof(kc);
		kc.ending_duration = 3.0f;
		kc.ending_view = FPV_KAMIKAZE_VIEW_SIGNAL_LOST;
		kc.ending_then = FPV_KAMIKAZE_THEN_RESPAWN;
		fpv_kamikaze_get_config(&kc);
		if (kc.ending_then > FPV_KAMIKAZE_THEN_NOTHING) kc.ending_then = FPV_KAMIKAZE_THEN_RESPAWN;
		sBoomDuration = std::max(0.0f, std::min(30.0f, kc.ending_duration));
		sBoom = kc.ending_view == FPV_KAMIKAZE_VIEW_CUTSCENE ? BOOM_CUTSCENE : BOOM_SIGNAL_LOST;
		sBoomThen = kc.ending_then;
		sBoomForever = sBoomThen == FPV_KAMIKAZE_THEN_NOTHING;
		sBoomTimer = 0.0f;
		Log("kamikaze: view %s for %.1f s, then %s", sBoom == BOOM_CUTSCENE ? "cutscene" : "signal lost", sBoomDuration,
		    kThenNames[sBoomThen]);
		if (sBoom == BOOM_CUTSCENE) BoomCameraStart();
		d.struct_size = sizeof(d);
		if (sBoomDuration <= 0.0f && !sBoomForever) {
			sBoom = BOOM_NONE;
			if (BoomThen()) return true;
		}
	}
	if (sBoom == BOOM_NONE) return false;
	sBoomTimer += dt;
	if (!sBoomForever && sBoomTimer >= sBoomDuration) return BoomThen();
	return false;
}
#endif

// --- input -----------------------------------------------------------------------------------------

// SFML scancodes to libfpv keys (letters and digits by their physical place, as libfpv wants)
static int FpvKey(sf::Keyboard::Scancode k) {
	using S = sf::Keyboard::Scan;
	if (k >= S::A && k <= S::Z) return 'A' + (int)(k - S::A);
	if (k >= S::Num1 && k <= S::Num9) return '1' + (int)(k - S::Num1);
	if (k >= S::F1 && k <= S::F12) return FPV_KEY_F1 + (int)(k - S::F1);
	switch (k) {
	case S::Num0: return '0';
	case S::Tab: return FPV_KEY_TAB;
	case S::Enter: case S::NumpadEnter: return FPV_KEY_ENTER;
	case S::Escape: return FPV_KEY_ESCAPE;
	case S::Space: return FPV_KEY_SPACE;
	case S::Left: return FPV_KEY_LEFT;
	case S::Right: return FPV_KEY_RIGHT;
	case S::Up: return FPV_KEY_UP;
	case S::Down: return FPV_KEY_DOWN;
	case S::PageUp: return FPV_KEY_PAGE_UP;
	case S::PageDown: return FPV_KEY_PAGE_DOWN;
	case S::Home: return FPV_KEY_HOME;
	case S::End: return FPV_KEY_END;
	case S::Insert: return FPV_KEY_INSERT;
	case S::Delete: return FPV_KEY_DELETE;
	case S::Backspace: return FPV_KEY_BACKSPACE;
	case S::LShift: return FPV_KEY_LSHIFT;
	case S::RShift: return FPV_KEY_RSHIFT;
	case S::LControl: return FPV_KEY_LCTRL;
	case S::RControl: return FPV_KEY_RCTRL;
	case S::LAlt: return FPV_KEY_LALT;
	case S::RAlt: return FPV_KEY_RALT;
	default: return FPV_KEY_NONE;
	}
}

// the drone is flown: its views, not the pilot view
static bool Piloting() {
	return sActive && !sPilotView;
}

static bool WantsKeys() {
	return sInited && ((Piloting() && game_mode == PLAYING) || fpv_overlay_is_open());
}

static void Key(int fpvKey, bool down) {
	if (fpvKey <= 0 || fpvKey >= 512) return;
	bool fkey = fpvKey >= FPV_KEY_F1 && fpvKey <= FPV_KEY_F12;
	if (down && !fkey && !WantsKeys()) return;
	if (!down && !sKeysDown[fpvKey] && !fkey) return;
	sKeysDown[fpvKey] = down;
	fpv_input_key(fpvKey, down ? 1 : 0);
}

// --- radios -------------------------------------------------------------------------------------
// libfpv reads radios itself (the drone's sticks and switches, the game controls on them). SFML
// lists a radio in USB joystick mode as one more joystick, and the game would take its sticks for
// the marble and the camera and its switches for restart, pause or screenshot: the radio's events
// are dropped. A radio is told from a gamepad as libfpv does it (input.cpp nameLooksLikeRadio, and
// sticks that aren't a gamepad's), and by the name of the radio libfpv flies with.

enum JoyKind { JOY_UNKNOWN, JOY_GAME, JOY_RADIO };
static JoyKind sJoyKind[sf::Joystick::Count];

static std::string Lower(std::string s) {
	for (char &c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}

static bool NameLooksLikeRadio(const std::string &lower) {
	static const char *const kWords[] = {"edgetx", "opentx", "radiomaster", "jumper", "frsky", "taranis",
		"tbs", "tango", "mambo", "crossfire", "elrs", "expresslrs", "boxer", "zorro", "tx16", "tx12", "pocket",
		"betafpv", "literadio", "flysky", "fs-i6", "spektrum", "dongle", "simulator", "rc transmitter",
		"radioking", "commando"};
	for (const char *w : kWords)
		if (lower.find(w) != std::string::npos) return true;
	return false;
}

static bool NameLooksLikeGamepad(const std::string &lower) {
	static const char *const kWords[] = {"xbox", "x-box", "xinput", "controller", "gamepad", "game pad",
		"dualshock", "dualsense", "playstation", "8bitdo", "logitech", "nintendo", "steam deck"};
	for (const char *w : kWords)
		if (lower.find(w) != std::string::npos) return true;
	return false;
}

// the radio libfpv flies with, by name (SDL's and SFML's names can differ a little)
static bool IsLibfpvRadio(const std::string &lower) {
	if (lower.empty()) return false;
	fpv_input_status st;
	std::memset(&st, 0, sizeof st);
	st.struct_size = sizeof st;
	if (fpv_input_get_status(&st) != FPV_OK || st.source != FPV_INPUT_SOURCE_RADIO || !st.device_name[0]) return false;
	std::string active = Lower(st.device_name);
	return active.find(lower) != std::string::npos || lower.find(active) != std::string::npos;
}

static std::string sJoyName[sf::Joystick::Count];

static bool IsRadio(unsigned id) {
	if (id >= sf::Joystick::Count) return false;
	if (sJoyKind[id] == JOY_UNKNOWN) {
		std::string name = sf::Joystick::getIdentification(id).name.toAnsiString();
		std::string lower = Lower(name);
		bool radio = NameLooksLikeRadio(lower);
		if (!radio && !NameLooksLikeGamepad(lower)) {
			// sticks and no D-pad hat: a radio (or a dongle); gamepads have a hat
			int sticks = 0;
			static const sf::Joystick::Axis kSticks[] = {sf::Joystick::X, sf::Joystick::Y, sf::Joystick::Z,
				sf::Joystick::R, sf::Joystick::U, sf::Joystick::V};
			for (sf::Joystick::Axis a : kSticks) sticks += sf::Joystick::hasAxis(id, a) ? 1 : 0;
			bool hat = sf::Joystick::hasAxis(id, sf::Joystick::PovX) || sf::Joystick::hasAxis(id, sf::Joystick::PovY);
			radio = sticks >= 4 && !hat;
		}
		sJoyKind[id] = radio ? JOY_RADIO : JOY_GAME;
		sJoyName[id] = lower;
		Log("joystick %u: %s (%s)", id, name.c_str(), radio ? "a radio: libfpv's, not the game's" : "the game's too");
	}
	if (sJoyKind[id] == JOY_RADIO) return true;
	// libfpv may take it as its radio later (a mapping made in F8 > Radio): from then on it's libfpv's
	if (IsLibfpvRadio(sJoyName[id])) {
		sJoyKind[id] = JOY_RADIO;
		Log("joystick %u: libfpv flies with it: libfpv's, not the game's", id);
		return true;
	}
	return false;
}

bool Event(const sf::Event &e) {
	if (!sInited) return false;
	using S = sf::Keyboard::Scan;
	switch (e.type) {
	case sf::Event::JoystickConnected:
	case sf::Event::JoystickDisconnected:
		if (e.joystickConnect.joystickId < sf::Joystick::Count) sJoyKind[e.joystickConnect.joystickId] = JOY_UNKNOWN;
		return false;
	case sf::Event::JoystickMoved:
		return IsRadio(e.joystickMove.joystickId);
	case sf::Event::JoystickButtonReleased:
		return IsRadio(e.joystickButton.joystickId);
	case sf::Event::LostFocus:
		ReleaseKeys();
		return false;
	case sf::Event::KeyPressed:
	case sf::Event::KeyReleased: {
		bool down = e.type == sf::Event::KeyPressed;
		S::Scancode sc = e.key.scancode;
		bool overlayWasOpen = fpv_overlay_is_open() != 0;
		Key(FpvKey(sc), down);
		if (sc == S::Escape) {
			// the Esc that closes the overlay (or a popup in it) is not the game's pause
			if (down && overlayWasOpen) sEscHeld = true;
			if (sEscHeld) {
				if (!down) sEscHeld = false;
				return true;
			}
		}
		if (overlayWasOpen || fpv_overlay_is_open()) return true;
		if (!down) return Piloting() && game_mode == PLAYING; // the game never saw them go down
		// the drone keys
		if (sc == S::F7) {
			sPressed |= P_TOGGLE;
			return true;
		}
		if (sc == S::F8) return true;
		if (sActive && sc == S::Y) {
			sPressed |= P_HERE;
			return true;
		}
		if (Piloting() && game_mode == PLAYING) {
			if (sc == S::F) sPressed |= P_PILOT;
			else if (sc == S::R) sPressed |= P_RESET;
			else if (sc == S::V) sPressed |= P_CAMERA;
			// the game keeps its pause and screenshot keys; the rest is the drone's
			if (sc == S::Escape) return false;
			if (e.key.code == SETTINGS.stg.control_mapping[SCREENSHOT] || e.key.code == SETTINGS.stg.control_mapping[PAUSE])
				return false;
			return true;
		}
		return false;
	}
	case sf::Event::TextEntered:
		if (fpv_overlay_is_open() && e.text.unicode >= 32 && e.text.unicode != 127) {
			sf::String s(e.text.unicode);
			std::basic_string<sf::Uint8> u8 = s.toUtf8();
			std::string txt(u8.begin(), u8.end());
			fpv_overlay_text(txt.c_str());
			return true;
		}
		return false;
	case sf::Event::MouseMoved:
		fpv_overlay_mouse_move((float)e.mouseMove.x, (float)e.mouseMove.y);
		return fpv_overlay_wants_input() != 0;
	case sf::Event::MouseButtonPressed:
	case sf::Event::MouseButtonReleased: {
		int b = e.mouseButton.button == sf::Mouse::Left ? 0 : e.mouseButton.button == sf::Mouse::Right ? 1 : 2;
		bool wants = fpv_overlay_wants_input() != 0;
		if (wants || e.type == sf::Event::MouseButtonReleased) {
			fpv_overlay_mouse_move((float)e.mouseButton.x, (float)e.mouseButton.y);
			fpv_overlay_mouse_button(b, e.type == sf::Event::MouseButtonPressed ? 1 : 0);
		}
		// while flying, the game's clicks (right: restart the level) wait
		return wants || (Piloting() && game_mode == PLAYING && e.type == sf::Event::MouseButtonPressed);
	}
	case sf::Event::MouseWheelScrolled:
		if (fpv_overlay_wants_input()) {
			if (e.mouseWheelScroll.wheel == sf::Mouse::VerticalWheel) fpv_overlay_mouse_wheel(0.0f, e.mouseWheelScroll.delta);
			else fpv_overlay_mouse_wheel(e.mouseWheelScroll.delta, 0.0f);
			return true;
		}
		return Piloting() && game_mode == PLAYING;
	case sf::Event::JoystickButtonPressed:
		if (IsRadio(e.joystickButton.joystickId)) return true;
		// the gamepad flies the drone (libfpv reads it): the game's restart and pause buttons wait
		return fpv_overlay_wants_input() || (Piloting() && game_mode == PLAYING);
	default:
		return false;
	}
}

bool BlocksGame() {
	return sInited && (fpv_overlay_wants_input() || (Piloting() && game_mode == PLAYING));
}

bool OverlayOpen() {
	return sInited && fpv_overlay_is_open();
}

static unsigned OverlayActions() {
	int shown = (sActive ? 1 : 0) | (sPilotView ? 2 : 0) | (sMorphChoice << 2);
	if (sActionsShown != shown) {
		sActionsShown = shown;
		fpv_overlay_set_action(ACTION_TOGGLE, !sActive ? "Launch the drone (F7)" : sPilotView ? "Back to the drone (F7)" : "Recall the drone (F7)");
		fpv_overlay_set_action(ACTION_PILOT, sActive && !sPilotView ? "Back to the marble, the drone left flying (F)" : nullptr);
		fpv_overlay_set_action(ACTION_RESET, sActive ? "Repair and respawn the drone (R)" : nullptr);
		fpv_overlay_set_action(ACTION_CAMERA, sActive && !sPilotView ? "Camera: FPV / chase / line of sight (V)" : nullptr);
		fpv_overlay_set_action(ACTION_HERE, sActive ? "Recall the drone and move the marble under it (Y)" : nullptr);
		static const char *const morph[] = {
			"Fractal motion while flying: 25 % (click for 50 %)",
			"Fractal motion while flying: 50 % (click for 100 %)",
			"Fractal motion while flying: 100 % (click to freeze it)",
			"Fractal motion while flying: frozen (click for 25 %)",
		};
		fpv_overlay_set_action(ACTION_MORPH, morph[sMorphChoice]);
	}
	unsigned pressed = 0;
	for (uint32_t id; (id = fpv_overlay_poll_action()) != 0;) {
		if (id == ACTION_TOGGLE) pressed |= P_TOGGLE;
		if (id == ACTION_PILOT) pressed |= P_PILOT;
		if (id == ACTION_RESET) pressed |= P_RESET;
		if (id == ACTION_CAMERA) pressed |= P_CAMERA;
		if (id == ACTION_HERE) pressed |= P_HERE;
		if (id == ACTION_MORPH) {
			sMorphChoice = (sMorphChoice + 1) % 4;
			SetMorphRate();
			Log("fractal motion while flying: %.0f %%", kMorphRates[sMorphChoice] * 100.0f);
		}
	}
	return pressed;
}

// the game controls on the radio; *radioPilot: its pilot view control, which flips either way
static unsigned ControlPresses(bool *radioPilot) {
	static const unsigned bits[CONTROL_COUNT] = { 0, P_TOGGLE, P_PILOT, P_CAMERA, P_RESET, P_HERE };
	unsigned pressed = 0;
	*radioPilot = false;
	for (uint32_t id = 1; id < CONTROL_COUNT; id++) {
		uint32_t presses = 0;
		fpv_control_poll(id, &presses);
		if (!presses) continue;
		pressed |= bits[id];
		if (id == CONTROL_PILOT) *radioPilot = true;
	}
	return pressed;
}

// --- self test -------------------------------------------------------------------------------------

static void TestStart() {
	// the level: an id or a name
	int id = atoi(sTestArg.c_str());
	std::string name = sTestArg.substr(0, sTestArg.find(','));
	std::string lname = name;
	std::transform(lname.begin(), lname.end(), lname.begin(), ::tolower);
	auto names = sScene->levels.getLevelNames();
	bool found = sScene->levels.LevelExists(id) && std::to_string(id) == name;
	if (!found) {
		for (auto &kv : names) {
			std::string n = kv.second;
			std::transform(n.begin(), n.end(), n.begin(), ::tolower);
			if (n.find(lname) != std::string::npos) {
				id = kv.first;
				found = true;
				break;
			}
		}
	}
	if (!found) {
		Log("test: no level '%s'; the levels:", name.c_str());
		for (auto &kv : names) Log("  %d %s", kv.first, kv.second.c_str());
		sWin->close();
		return;
	}
	Log("test: playing level %d '%s'", id, names[id].c_str());
	PlayLevel(sScene, sWin, id);
}

static void TestFly() {
	sTestTime += 1.0f / 60.0f;
	float t = sTestTime;
	float ch[FPV_CHANNEL_COUNT];
	for (int i = 0; i < FPV_CHANNEL_COUNT; i++) ch[i] = -1.0f;
	ch[0] = ch[1] = ch[3] = 0.0f;
	ch[2] = -1.0f;
	ch[5] = 1.0f; // angle mode
	if (!sTestSit) {
		if (t > 0.5f) ch[4] = 1.0f; // arm
		if (t > 1.0f) {
			// hold about 1.5 m above the ground, cruise forward slowly after 3 s
			float target = 1.5f;
			float alt = sFrame.altitude < 0.0f ? target : sFrame.altitude;
			float climb = V(sFrame.velocity).dot(UpAt(V(sFrame.position)));
			float thr = -0.45f + 0.6f * (target - alt) - 0.3f * climb;
			ch[2] = std::max(-1.0f, std::min(0.6f, thr));
		}
		if (t > 3.0f) ch[1] = 0.15f;
#ifdef LIBFPV_KAMIKAZE
		if (sTestKamikaze && t > 4.0f) ch[10] = 1.0f; // bomb arm: the impact fuse is live
		if (sTestKamikaze && t > 6.0f) ch[11] = 1.0f; // explode
#endif
	}
	fpv_input_set_channels(ch, FPV_CHANNEL_COUNT);
}

static void TestLog() {
	Vector3f p = V(sFrame.position);
	float clear = sFrac.DE(p / sScale) * sScale; // (inside: a tiny negative whatever the depth)
	sTestMinClear = std::min(sTestMinClear, clear);
	if (sTestFrames % 15 == 0) {
		Vector3f up = UpAt(p), body = QuatRotate(sFrame.rotation, Vector3f(0, 1, 0));
		Log("  tilt from the local up %.1f deg (up %.2f %.2f %.2f)",
		    std::acos(std::max(-1.0f, std::min(1.0f, body.dot(up)))) * 57.2958f, up.x(), up.y(), up.z());
		Log("t=%.2f pos %.2f %.2f %.2f speed %.1f km/h alt %.2f clearance %.3f m (min %.3f) props %.0f %.0f %.0f %.0f %% "
		    "flags 0x%x impacts %u morph %.1f (rate %.2f) arm '%s'",
		    sTestTime, p.x(), p.y(), p.z(), sFrame.speed_kmh, sFrame.altitude, clear, sTestMinClear,
		    sFrame.motors[0].prop_damage * 100.0f, sFrame.motors[1].prop_damage * 100.0f,
		    sFrame.motors[2].prop_damage * 100.0f, sFrame.motors[3].prop_damage * 100.0f, sFrame.flags,
		    sFrame.impact_count, sScene->morph_time, sScene->morph_rate, sFrame.arming_disable_text);
		if (sTestMaxSurface > 0.0f) Log("  carried at up to %.2f m/s", sTestMaxSurface);
		sTestMaxSurface = 0.0f;
	}
}

static void TestUpdate() {
	if (!sTest) return;
	sTestFrames++;
	if (sTestStage == 0) {
		if (game_mode == MAIN_MENU || game_mode == FIRST_START) {
			if (sTestFrames > 30) {
				TestStart();
				sTestStage = 1;
				sTestFrames = 0;
			}
		}
		return;
	}
	if (sTestStage == 1) {
		static bool moved;
		if (!Playable()) sTestFrames = 0;
		if (Playable() && !moved && sTestRound != 0.0f && sScene->level_copy.planet) {
			moved = true;
			sTestFrames = 0;
			// round the planet: the marble moved that many degrees about Z, a little up, to fall there
			float a = sTestRound * 3.14159265f / 180.0f;
			Vector3f m = sScene->marble_pos;
			m = Vector3f(m.x() * std::cos(a) - m.y() * std::sin(a), m.x() * std::sin(a) + m.y() * std::cos(a), m.z());
			sScene->marble_pos = m * 1.02f;
			sScene->marble_vel.setZero();
			Log("test: the marble moved %.0f degrees round the planet", sTestRound);
		}
		if (Playable() && sTestFrames > (sTestRound != 0.0f ? 150 : 30)) {
			sPressed |= P_TOGGLE;
			sTestStage = 2;
			sTestTime = 0.0f;
			sTestFrames = 0;
		}
		return;
	}
	if (sTestStage == 2) {
		if (!sActive) {
			Log("test: the flight ended at %.1f s", sTestTime);
			sTestStage = 3;
			return;
		}
		if (fpv_overlay_is_open()) fpv_overlay_set_open(0); // a radio setup wizard would swallow the script
		if (sHaveFrame) {
			TestFly();
			TestLog();
		}
		if (sTestTime > sTestSecs) {
			Log("test: done: min clearance %.3f m, %d ticks inside the fractal, %u detonations", sTestMinClear,
			    sTestInsideTicks,
#ifdef LIBFPV_KAMIKAZE
			    sDetonations
#else
			    0u
#endif
			);
			sTestStage = 3;
		}
		return;
	}
	if (sTestStage == 3) {
		Recall();
		sWin->close();
		sTestStage = 4;
	}
}

// --- every frame -----------------------------------------------------------------------------------

static void EnsureGl() {
	sf::Uint64 ctx = sf::Context::getActiveContextId();
	if (ctx != sGlContext) {
		// a new window (fullscreen toggled): its context has none of our VAOs and FBOs
		sGlContext = ctx;
		sGlReady = fpv_mm_gl::Init();
	}
}

// the drone in the scene, as the shaders draw it
static void UpdateDroneDraw() {
	Scene::DroneDraw &dd = sScene->drone_draw;
	bool hidden = !sActive || !sHaveFrame || (sCamMode == CAM_FPV && !sPilotView);
#ifdef LIBFPV_KAMIKAZE
	hidden = hidden || sBoom != BOOM_NONE || (sFrame.flags & FPV_DRONE_DETONATED);
	if (sBoom == BOOM_CUTSCENE && !sPilotView) hidden = true;
#endif
	if (sActive && sHaveFrame && sCamMode == CAM_FPV && !sPilotView) hidden = true;
	dd.visible = !hidden;
	dd.scale = 1.0f / sScale;
	dd.position = V(sFrame.position) / sScale;
	for (int c = 0; c < 3; c++) {
		Vector3f axis = QuatRotate(sFrame.rotation, Vector3f(c == 0, c == 1, c == 2));
		dd.rotation.col(c) = axis;
	}
	const fpv_motor_state &m0 = sFrame.motors[0];
	if (m0.position[0] != 0.0f || m0.position[2] != 0.0f)
		dd.motor = Vector3f(std::fabs(m0.position[0]), m0.position[1], std::fabs(m0.position[2]));
	for (int i = 0; i < 4; i++) {
		const fpv_motor_state &m = sFrame.motors[i];
		int q = (m.position[0] > 0.0f ? 1 : 0) + (m.position[2] > 0.0f ? 2 : 0);
		dd.props[q] = m.prop_damage >= 1.0f ? 2.0f : std::fabs(m.rpm) > 1500.0f ? 1.0f : 0.0f;
		dd.prop_angle[q] = sPropAngle[i];
	}
#ifdef LIBFPV_KAMIKAZE
	if (sBlastAge >= 0.0f) {
		float a = sBlastAge, r = a < 0.35f ? 3.0f * a / 0.35f : 3.0f * (1.0f - std::min(1.0f, (a - 0.35f) / 1.2f));
		dd.blast = Eigen::Vector4f(sBoomPos[0] / sScale, sBoomPos[1] / sScale, sBoomPos[2] / sScale, std::max(0.0f, r) / sScale);
		dd.blast_glow = std::max(0.0f, 1.0f - a / 1.6f);
		if (a > 1.6f) sBlastAge = -1.0f;
	} else {
		dd.blast[3] = 0.0f;
	}
#endif
}

// A moving surface carries the drone. libfpv's planes from the raycast stand still between
// refreshes, so a surface closing in on the drone (the morphing fractal, the marble it shoves)
// would sink into one resting on it or brushing it. Near a surface that comes closer faster than
// the drone moves away, the drone gets the surface's speed along the normal, as a lift carries it.
// Once per new frame: the game ticks more often than libfpv's frames come, and a push on a frame's
// velocity again before the next would add up.
static void Carry() {
	if (sHaveLastMarble && sFrame.sim_time <= sLastCarrySim) return;
	float dt = sHaveLastMarble ? (float)(sFrame.sim_time - sLastCarrySim) : 0.0f;
	sLastCarrySim = sFrame.sim_time;
	Vector3f p = V(sFrame.position), v = V(sFrame.velocity), push = Vector3f::Zero();
	if (sAnimated) {
		Vector3f g = p / sScale;
		// how fast the distance to the surface shrinks: its speed along the normal there
		float closing =
		    -(sFracAfter.DE(g) - sFracBefore.DE(g)) / (2.0f * kMorphStep) * sScale * sScene->morph_rate * 60.0f;
		closing = std::min(closing, kMaxSurfaceSpeed);
		// touching the frame, or by its own motion it would by the next tick (a drone falling onto it
		// lands as on still ground)
		if (closing > 0.0f && sFrac.DE(g) * sScale < kCarryReach + closing * std::max(dt, 1.0f / 60.0f) * 1.5f) {
			{
				Vector3f n = sFrac.Normal(g, kNormalScale / sScale);
				float away = v.dot(n);
				if (away < closing) push += n * (closing - away);
				if (sTest) sTestMaxSurface = std::max(sTestMaxSurface, closing);
			}
		}
	}
	Vector3f m = sScene->marble_pos * sScale;
	if (sHaveLastMarble && dt > 0.001f) {
		Vector3f mv = (m - sLastMarble) / dt, off = p - m;
		float r = sScene->marble_rad * sScale, len = off.norm();
		if (mv.norm() < 30.0f && len > 1e-4f && len - r < kCarryReach) {
			Vector3f n = off / len;
			float closing = mv.dot(n), away = (v + push).dot(n);
			if (closing > 0.0f && away < closing) push += n * (closing - away);
		}
	}
	sLastMarble = m;
	sHaveLastMarble = true;
	if (push.squaredNorm() > 1e-6f) {
		float pv[3] = { push.x(), push.y(), push.z() };
		fpv_drone_push(sDrone, pv, 0);
	}
}

void Update(float) {
	if (!sInited) return;
	float dt = sClock.restart().asSeconds();
	if (dt > 0.1f) dt = 0.1f;
	EnsureGl();
	if (sSound) sSound->setVolume(SETTINGS.stg.fx_volume);
	TestUpdate();
	bool radioPilot = false;
	unsigned pressed = sPressed | OverlayActions() | ControlPresses(&radioPilot);
	sPressed = 0;
	bool playable = Playable();
	bool paused = game_mode == PAUSED;

	if (sActive) {
		bool lost = (!playable && !paused) || sScene->GetLevel() != sLevel;
		if (lost || (!sPilotView && (pressed & P_TOGGLE))) {
			if (lost)
				Log("the flight ends: game mode %d, marble mode %d, level %d", (int)game_mode, (int)sScene->GetMode(),
				    sScene->GetLevel());
			Recall();
			return;
		}
		if (sPilotView && ((pressed & P_TOGGLE) || radioPilot)) BackToDrone();
		else if (!sPilotView && (pressed & P_PILOT)) ToPilot();
	} else {
		if ((pressed & P_TOGGLE) && playable) Deploy();
		if (!sActive) return;
	}
	if (paused != sPaused) {
		sPaused = paused;
		fpv_set_paused(paused ? 1 : 0);
	}
	if (paused) return; // the flight waits with the game

	if ((pressed & P_HERE) && MoveMarbleHere()) return;
	if (pressed & P_RESET) {
		Respawn();
#ifdef LIBFPV_KAMIKAZE
		sBoom = BOOM_NONE;
#endif
	}
	if ((pressed & P_CAMERA) && !sPilotView) sCamMode = (sCamMode + 1) % CAM_COUNT;
#ifdef LIBFPV_KAMIKAZE
	if (sBlastAge >= 0.0f) sBlastAge += dt;
	if (KamikazeUpdate(dt)) return;
#endif
	UpdateViewAndPilot();

	// the flight up to now, against the fractal as it is this frame
	PrepareWorld();
	sTick++;
	sTime += dt;
	SetGravity(V(sFrame.position));
	if (fpv_drone_tick(sDrone, dt, &sFrame) != FPV_OK) return;
	if (!sHaveFrame) {
		sWarmup += dt;
		if ((sFrame.sim_time - sSpawnSimTime < 0.05 && sWarmup < 0.5f) ||
		    (sFrame.position[0] == 0.0f && sFrame.position[1] == 0.0f && sFrame.position[2] == 0.0f)) {
			memcpy(sFrame.position, sSpawnPos, sizeof(sSpawnPos));
			memcpy(sFrame.rotation, sSpawnRot, sizeof(sSpawnRot));
			sFrame.impact_count = 0;
			UpdateDroneDraw();
			return;
		}
	}
	sHaveFrame = true;
	Carry();
	if (sTest) {
		static float lastSpeed;
		float sp = V(sFrame.velocity).norm();
		if (sp - lastSpeed > 5.0f)
			Log("jolt: %.1f -> %.1f m/s at %.2f %.2f %.2f, vel %.1f %.1f %.1f, inside %d", lastSpeed, sp,
			    sFrame.position[0], sFrame.position[1], sFrame.position[2], sFrame.velocity[0], sFrame.velocity[1],
			    sFrame.velocity[2], sFrac.DE(V(sFrame.position) / sScale) < 0.0f);
		if (sp - lastSpeed > 5.0f) {
			for (uint32_t k = 0; k < sFrame.impact_count && k < FPV_MAX_IMPACTS; k++) {
				const fpv_impact &im = sFrame.impacts[k];
				Log("  impact at %.2f %.2f %.2f normal %.2f %.2f %.2f speed %.1f object %u motor %d", im.position[0],
				    im.position[1], im.position[2], im.normal[0], im.normal[1], im.normal[2], im.speed, im.object_id,
				    im.motor_index);
			}
			Vector3f m = sScene->marble_pos * sScale, mv = sScene->marble_vel * sScale * 60.0f;
			Log("  marble at %.2f %.2f %.2f moving %.1f %.1f %.1f m/s, %.2f m from the drone", m.x(), m.y(), m.z(), mv.x(),
			    mv.y(), mv.z(), (m - V(sFrame.position)).norm());
		}
		lastSpeed = sp;
	}
	for (int i = 0; i < 4; i++) {
		sPropAngle[i] += sFrame.motors[i].rpm / 60.0f * 6.2831853f * dt * sFrame.motors[i].spin_direction;
		sPropAngle[i] = std::fmod(sPropAngle[i], 6.2831853f);
	}
	float impact = 0.0f;
	for (uint32_t i = 0; i < sFrame.impact_count && i < FPV_MAX_IMPACTS; i++) impact = std::max(impact, sFrame.impacts[i].speed);
	if (impact > 1.0f) PlayBounce(impact);

	// Crushed: the fractal closed in on the drone's centre and kept it (it moved faster than the
	// planes could push, or through a fold) for a quarter of a second. Its props break, as the
	// marble shatters, and it is put back outside the nearest way.
	Vector3f g = V(sFrame.position) / sScale;
	bool detonated = false;
#ifdef LIBFPV_KAMIKAZE
	detonated = (sFrame.flags & FPV_DRONE_DETONATED) != 0;
#endif
	if (sFrac.DE(g) < 0.0f && !detonated) {
		sInside++;
		if (sTest) sTestInsideTicks++;
		if (sInside >= 15) {
			float dist;
			Vector3f dir = ExitFrom(g, 3.0f, &dist);
			if (dir.squaredNorm() < 0.5f) dir = UpAt(V(sFrame.position));
			// on out that way to where the frame has room (the nearest way out of a closing gap is
			// often the gap)
			Vector3f to = V(sFrame.position) + dir * (dist + kDroneRoom);
			for (int i = 0; i < 40 && !HasRoom(to, UpAt(to)); i++) {
				to += dir * 0.05f;
				dist += 0.05f;
			}
			float pos[3];
			Put(pos, to);
			fpv_drone_damage_props(sDrone, -1, 1.0f);
			fpv_drone_reset(sDrone, pos, sFrame.rotation);
			sScene->sound_shatter.setVolume(SETTINGS.stg.fx_volume);
			sScene->sound_shatter.play();
			Log("crushed by the fractal: pushed out %.2f m to %.2f %.2f %.2f", dist + kDroneRoom, pos[0], pos[1], pos[2]);
			if (sTest) {
				// solid within 25 cm of where it was, along each axis: squeezed from both sides or not
				static const Vector3f ax[] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
				char buf[64];
				int k = 0;
				for (const Vector3f &a : ax) buf[k++] = sFrac.DE(g + a * (0.25f / sScale)) < 0.0f ? '#' : '.';
				buf[k] = 0;
				Log("  around it (+x -x +y -y +z -z): %s", buf);
			}
			sInside = 0;
		}
	} else {
		sInside = 0;
	}
	UpdateDroneDraw();
}

// --- drawing ---------------------------------------------------------------------------------------

void BeforeRender() {
	if (!sInited) return;
	UpdateDroneDraw();
	const fpv_camera *c = ActiveCamera();
	Scene::ViewOverride &v = sScene->view_override;
	if (!c) {
		v.active = false;
		return;
	}
	Vector3f f = V(c->forward).normalized(), u = V(c->up).normalized();
	Vector3f r = f.cross(u).normalized(); // right-handed: right = forward x up
	float nearPlane = std::max(0.01f, std::min(c->near_plane, 0.1f)) / sScale;
	v.active = true;
	v.position = V(c->position) / sScale + f * nearPlane;
	v.dirx = r;
	v.diry = u;
	v.dirz = f;
	v.size = nearPlane;
	sRend->camera.SetFOV(CameraFov(c));
	sRend->camera.SetBokehRadius(0.0f); // the game's depth of field focuses on the marble
}

bool DrawScene(sf::Texture &main_txt) {
	if (!sInited || !GogglesView() || !sGlReady) return false;
	sf::Vector2u ws = sWin->getSize();
	sf::Vector2u ts = main_txt.getSize();
#ifdef LIBFPV_KAMIKAZE
	if (sBoom == BOOM_SIGNAL_LOST && !(sFrame.video_feed.flags & FPV_VIDEO_FEED_NOISE)) {
		// a lost feed with the noise off: our own static, and libfpv's blank OSD over it
		fpv_mm_gl::Static((int)ws.x, (int)ws.y, sTime);
		fpv_mm_gl::Draw(fpv_osd_draw_data(&sFrame, (float)ws.x, (float)ws.y, FPV_OSD_STYLE_ANALOG), (int)ws.x, (int)ws.y);
		sWin->resetGLStates();
		return true;
	}
#endif
	fpv_mm_gl::Goggles(sFrame, main_txt.getNativeHandle(), (int)ts.x, (int)ts.y, (int)ws.x, (int)ws.y);
	sWin->resetGLStates();
	return true;
}

bool HidesHud() {
	return sInited && CameraActive();
}

void DrawOverlay() {
	if (!sInited || !sGlReady) return;
	static sf::Clock clock;
	float dt = clock.restart().asSeconds();
	sf::Vector2u ws = sWin->getSize();
	float scale = ws.y > 900 ? (float)ws.y / 900.0f : 1.0f;
	fpv_overlay_set_display((float)ws.x, (float)ws.y, scale);
	fpv_mm_gl::Draw(fpv_overlay_render(dt), (int)ws.x, (int)ws.y);
	// test runs: the game's own view before the launch, then the window at a few points of the flight
	static bool gameShot;
	if (sTest && sTestStage == 1 && sTestFrames >= 25 && !gameShot) {
		gameShot = true;
		std::string path = sConfigDir + "/fpv_shot_game.bmp";
		fpv_mm_gl::SaveBmp(path.c_str(), (int)ws.x, (int)ws.y);
		if (getenv("MM_FPV_TEST_SCREENSHOT")) TakeScreenshot();
	}
	if (sTest && sTestStage == 2 && sHaveFrame) {
		static const float shots[] = { 2.0f, 5.0f, 9.0f, 14.0f };
		if (sTestShot < 4 && sTestTime >= shots[sTestShot]) {
			char path[1024];
			snprintf(path, sizeof(path), "%s/fpv_shot%d.bmp", sConfigDir.c_str(), sTestShot++);
			fpv_mm_gl::SaveBmp(path, (int)ws.x, (int)ws.y);
			Log("test: saved %s", path);
		}
	}
	sWin->resetGLStates();
}

} // namespace fpv_mm

#endif
