#pragma once
// FPV drone mode for Marble Marcher, built on libfpv (Betaflight in the loop): FPV_DRONE.md.
// Main.cpp calls these; everything is a no-op until fpv_mm::Init has run.
#ifdef FPV_DRONE

#include <SFML/Graphics.hpp>

class Scene;
class Renderer;

namespace fpv_mm {

// after the window and its GL context exist (ApplySettings), once
void Init(sf::RenderWindow &window, Scene &scene, Renderer &renderer, const std::string &config_dir);
void Shutdown();

// Every window event, before the game sees it. True: the event is the drone's (or the overlay's)
// and the game must not act on it.
bool Event(const sf::Event &event);

// The marble's and the game camera's controls go to the drone (or the overlay) this frame.
bool BlocksGame();
// The overlay (F8) is open: the game must not hide or re-centre the mouse.
bool OverlayOpen();

// Once per game frame, after the game's own update (UpdateMarble/UpdateCamera): launches and
// recalls, the flight up to now.
void Update(float dt);

// Before the scene renders: the drone camera instead of the game's, and the drone in the scene.
void BeforeRender();
// After the scene rendered into main_txt: true if the goggles were drawn into the window (the
// game must not draw its sprite then).
bool DrawScene(sf::Texture &main_txt);
// The game's HUD (timer, arrow, texts) is off: a drone camera is on screen.
bool HidesHud();
// Last thing before window.display(): the OSD and libfpv's overlay.
void DrawOverlay();

} // namespace fpv_mm

#endif
