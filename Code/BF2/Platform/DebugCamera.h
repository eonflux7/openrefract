// [CHOSEN, not recovered] Client debug tool: a free-flying camera that replaces the rendered view.
// F8 in a loaded level turns it on at the current view and off again. Only the client draws from it;
// the player, the server and the game state are unchanged, so sound follows the player and the server
// sends updates only for objects near the player. The platform host feeds it keys and mouse motion and
// keeps them from the game while it is on (Linux: SDLHost); BF2Render::render asks it for the view
// after the player's and the input script's. Client images only (!DEDICATED).
//
// Controls while on: mouse to look, W/A/S/D to move, Space or E up, Ctrl or Q down (world up),
// Shift five times faster, Alt five times slower, the wheel scales the base speed.
#ifndef PLATFORM_DEBUGCAMERA_H
#define PLATFORM_DEBUGCAMERA_H

namespace dice {
namespace hfe {
namespace debugcamera {

class DebugCamera
{
public:
    // Turns the camera on at the last view the engine chose, or off. Refuses to turn on (and logs it)
    // until a level view has been seen. Returns whether the camera is on afterwards.
    bool toggle();
    bool active() const { return m_on; }

    // Host input while the camera is on. `dik` is the DirectInput key code the host uses for the
    // game. Returns true when the key is one of the camera's, which the host then keeps from the game.
    bool key(unsigned char dik, bool down);
    static bool isCameraKey(unsigned char dik);
    void mouseMotion(float dx, float dy);           // relative counts, x right, y down
    void wheel(float notches);                      // positive away from the user
    void releaseKeys();                             // focus lost: nothing stays held

    // Called by BF2Render::render each level frame with the transformation the engine chose (rows
    // right, up, forward, position, as ICameraObject::getTransformation returns it). Advances the
    // camera by the real time since the last call and, while it is on, fills `out` with its own
    // transformation and returns true.
    bool view(const float engineTransform[16], float out[16]);
    // Called when no level is drawn: the camera turns off and forgets the last view.
    void levelGone();

private:
    bool m_on = false;
    bool m_haveView = false;
    float m_engine[5] = {};         // x, y, z, yaw, pitch (degrees) of the engine's last view
    float m_pose[5] = {};           // the camera's own, same layout
    float m_speed = 20.0f;          // metres a second before Shift/Alt
    bool m_keys[8] = {};            // forward, back, left, right, up, down, fast, slow
    double m_lastTime = -1.0;
};

DebugCamera& debugCamera();

} // namespace debugcamera
} // namespace hfe
} // namespace dice

#endif
