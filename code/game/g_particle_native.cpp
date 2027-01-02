// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_particle_native.h"
extern "C" {
#include "g_fx.h"
}
#include "g_public.h"

namespace {
/** Record offsets, sizes and limits of fx/particle.c. */
constexpr int kListNextOffset = 68;
constexpr int kParticleViewmaskOffset = 48;
} // namespace

/** Returns the scale of the particles for the players on screen. */
void ParticleUnit::particleGetScale() {
    ctx->f[0] = dfs_particleScale(sword(globals.local_count));
}

/** Sets the views that show a particle. */
void ParticleUnit::particleSetViewmask() {
    if (arg(0)) {
        *memory<uint32_t>(arg(0) + kParticleViewmaskOffset) = arg(1);
    }
}

/** Returns the last particle of a group. */
void ParticleUnit::getlastinusedlist() {
    auto node = *memory<uint32_t>(globals.groups + arg(0) * kWordBytes);
    while (node) {
        auto next = *memory<uint32_t>(node + kListNextOffset);
        if (!next) {
            break;
        }
        node = next;
    }
    result(node);
}

/** Tells the listener of an explosion and then runs its damage, which is all that one tick of an
 *  explosion particle does. */
void ParticleUnit::particleExplosionTick() {
    // From an explosion particle: its radius, centre and the other arguments of its damage.
    constexpr uint32_t kRadius = 12, kCentre = 28, kKind = 932, kFirst = 936, kSecond = 948,
                       kSource = 960, kOwner = 964;
    constexpr uint32_t kCentreFloats = 3;
    const uint32_t particle = arg(0);
    const float radius = *memory<float>(particle + kRadius);
    if (const auto blasted = game_body_hooks().blasted; blasted && !game_demo_replaying(ram)) {
        blasted(particle, memory<float>(particle + kCentre, kCentreFloats), radius);
    }
    ctx->f[kFpArg0] = radius;
    nestedCall(globals.explosionDamage, 0,
               {word(particle + kOwner), particle + kCentre, word(particle + kKind),
                particle + kFirst, particle + kSecond, word(particle + kSource)});
}
