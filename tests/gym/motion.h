// Picture gym: the scripted motions that both floor emitters use, so the old and the new model get one input.
#pragma once
#include <cmath>

namespace gym {

struct PartAt {
    float x, z;
    bool down; // the part touches the floor
};

// A body that lies 40 s and is then pulled 3 m along a gentle S curve at 60 cm/s.
inline float dragTravel(float t, float restSec, float speed) { return t < restSec ? 0.f : (t - restSec) * speed; }
inline PartAt dragTorso(float travel) { return {travel, 45.f * std::sin(travel / 95.f), true}; }

// "Tumble": a body that is pulled and turns over while it moves. The torso slides all the time. An arm lifts,
// swings, and lands again each 0.8 s, about 20 cm from where it left the floor. A leg trails behind and sweeps
// from side to side. At the start all three lie in the pool. No part moves before the pull, and the limbs have
// no blood of their own: what they leave is what they took from the floor.
constexpr int tumbleParts = 3;
constexpr float tumbleRadius[tumbleParts] = {9.2f, 4.8f, 4.8f};
inline PartAt tumblePart(int part, float travel, float t) {
    const PartAt torso = dragTorso(travel);
    if (part == 0) return torso;
    if (part == 1) { // the arm: down for 0.45 s, in the air for 0.35 s, and it lands at another side each time
        const float cycle = std::fmod(t, 0.8f);
        return {torso.x + 12.f + 7.f * std::sin(t * 5.f), torso.z - 15.f - 4.f * std::cos(t * 3.1f), cycle < 0.45f};
    }
    return {torso.x - 16.f, torso.z + 20.f * std::sin(t * 2.3f), true}; // the leg
}

} // namespace gym
