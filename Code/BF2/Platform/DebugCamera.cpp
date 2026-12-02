// [CHOSEN, not recovered] Client debug tool: the free-flying debug camera (DebugCamera.h).
#include "DebugCamera.h"
#if !DEDICATED && (defined(__APPLE__) || defined(_WIN32) || defined(BF2_LINUX_CLIENT))
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dice {
namespace hfe {
namespace debugcamera {

namespace {
const float kPi = 3.14159265f;
const float kDegreesPerCount = 0.12f;   // mouse look
const float kWheelStep = 1.25f;         // base speed factor per wheel notch
const float kMinSpeed = 0.5f, kMaxSpeed = 2000.0f;

enum Key { Forward, Back, Left, Right, Up, Down, Fast, Slow, KeyCount };

// DirectInput key codes the host sends.
int keyIndex(unsigned char dik)
{
    switch (dik)
    {
    case 0x11: return Forward;              // W
    case 0x1F: return Back;                 // S
    case 0x1E: return Left;                 // A
    case 0x20: return Right;                // D
    case 0x39: case 0x12: return Up;        // Space, E
    case 0x1D: case 0x9D: case 0x10: return Down;   // Ctrl (left, right), Q
    case 0x2A: case 0x36: return Fast;      // Shift (left, right)
    case 0x38: case 0xB8: return Slow;      // Alt (left, right)
    default: return -1;
    }
}

double now()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
} // namespace

DebugCamera& debugCamera()
{
    static DebugCamera camera;
    return camera;
}

bool DebugCamera::toggle()
{
    if (m_on)
    {
        m_on = false;
        std::fprintf(stderr, "[freecam] off\n");
        std::fflush(stderr);
        return false;
    }
    if (!m_haveView)
    {
        std::fprintf(stderr, "[freecam] refused: no level view yet\n");
        std::fflush(stderr);
        return false;
    }
    std::memcpy(m_pose, m_engine, sizeof(m_pose));
    releaseKeys();
    m_lastTime = -1.0;
    m_on = true;
    std::fprintf(stderr, "[freecam] on at %.1f %.1f %.1f yaw %.1f pitch %.1f\n",
                 m_pose[0], m_pose[1], m_pose[2], m_pose[3], m_pose[4]);
    std::fflush(stderr);
    return true;
}

bool DebugCamera::isCameraKey(unsigned char dik)
{
    return keyIndex(dik) >= 0;
}

bool DebugCamera::key(unsigned char dik, bool down)
{
    const int index = keyIndex(dik);
    if (index < 0)
        return false;
    m_keys[index] = down;
    return true;
}

void DebugCamera::mouseMotion(float dx, float dy)
{
    if (!m_on)
        return;
    m_pose[3] = std::fmod(m_pose[3] + dx * kDegreesPerCount, 360.0f);
    m_pose[4] = std::max(-89.0f, std::min(89.0f, m_pose[4] - dy * kDegreesPerCount));
}

void DebugCamera::wheel(float notches)
{
    if (!m_on)
        return;
    m_speed = std::max(kMinSpeed, std::min(kMaxSpeed, m_speed * std::pow(kWheelStep, notches)));
    std::fprintf(stderr, "[freecam] speed %.1f m/s\n", m_speed);
    std::fflush(stderr);
}

void DebugCamera::releaseKeys()
{
    for (bool& held : m_keys)
        held = false;
}

bool DebugCamera::view(const float engineTransform[16], float out[16])
{
    // The engine's pose, kept for the next toggle: forward is the third row, position the fourth.
    const float* f = engineTransform + 8;
    m_engine[0] = engineTransform[12];
    m_engine[1] = engineTransform[13];
    m_engine[2] = engineTransform[14];
    m_engine[3] = std::atan2(f[0], f[2]) * 180.0f / kPi;
    m_engine[4] = std::asin(std::max(-1.0f, std::min(1.0f, f[1]))) * 180.0f / kPi;
    m_haveView = true;

    const double time = now();
    const float dt = m_lastTime < 0.0 ? 0.0f : static_cast<float>(std::min(0.1, time - m_lastTime));
    m_lastTime = time;
    if (!m_on)
        return false;

    // Left-handed, y up: yaw turns from +z towards +x, positive pitch looks up (as InputScript).
    const float yaw = m_pose[3] * kPi / 180.0f, pitch = m_pose[4] * kPi / 180.0f;
    const float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
    const float right[3] = {cy, 0.0f, -sy};
    const float up[3] = {-sp * sy, cp, -sp * cy};
    const float forward[3] = {cp * sy, sp, cp * cy};

    float speed = m_speed;
    if (m_keys[Fast]) speed *= 5.0f;
    if (m_keys[Slow]) speed *= 0.2f;
    const float along = float(m_keys[Forward]) - float(m_keys[Back]);
    const float side = float(m_keys[Right]) - float(m_keys[Left]);
    const float lift = float(m_keys[Up]) - float(m_keys[Down]);
    const float step = speed * dt;
    for (int i = 0; i < 3; ++i)
        m_pose[i] += (forward[i] * along + right[i] * side) * step;
    m_pose[1] += lift * step;

    const float rows[16] = {
        right[0],   right[1],   right[2],   0.0f,
        up[0],      up[1],      up[2],      0.0f,
        forward[0], forward[1], forward[2], 0.0f,
        m_pose[0],  m_pose[1],  m_pose[2],  1.0f};
    std::memcpy(out, rows, sizeof(rows));
    return true;
}

void DebugCamera::levelGone()
{
    if (m_on)
    {
        std::fprintf(stderr, "[freecam] off: level gone\n");
        std::fflush(stderr);
    }
    m_on = false;
    m_haveView = false;
    releaseKeys();
    m_lastTime = -1.0;
}

} // namespace debugcamera
} // namespace hfe
} // namespace dice
#endif
